# FastCDC

FastCDC is a content-defined chunking (CDC) algorithm for data deduplication. Unlike fixed-size chunking (FSC), CDC selects boundaries based on file content, preventing byte insertions or deletions near the beginning of a file from shifting all subsequent boundaries. Compared with classic Rabin CDC, FastCDC uses faster rolling hashing and optimized hash-judgment, sub-minimum cut-point skipping, and normalized chunking techniques to reduce CPU overhead.

Reference paper:

- [The Design of Fast Content-Defined Chunking for Data Deduplication Based Storage Systems](https://doi.org/10.1109/TPDS.2020.2984632)

This document distinguishes between the paper’s description and the repository implementation. The paper describes the general FastCDC algorithms and experimental results. The repository uses fixed 16/32/64 KB parameters, a SplitMix64-generated Gear table, sparse masks, and two-byte rolling. Changing the Gear table, mask rule, or chunk-size parameters changes cut points and makes existing chunk indexes incompatible.

## C++ API

The core interface returns the length of the next chunk:

```cpp
uint64_t fastcdc(const void* data, uint64_t size);
```

Semantics:

- If `size < chunk_size_max`, the remaining data is returned as the final chunk.
- If `size >= chunk_size_max`, the function returns a content-defined cut position in `[chunk_size_min, chunk_size_max]`.
- If no cut point is found before `chunk_size_max`, the function returns `chunk_size_max`.
- The caller must provide a valid buffer containing at least `size` bytes.

## 1. Why CDC?

A typical block-level deduplication pipeline is:

```text
Read data
  -> Content-defined chunking
  -> Calculate cryptographic hash
  -> Query fingerprint index
  -> Remove or store duplicate blocks
```

Fixed-size chunking uses byte offsets as boundaries. Inserting or deleting bytes near the beginning of a file shifts every subsequent fixed boundary, even if most of the file remains unchanged. Consequently, deduplication may fail to recognize otherwise identical blocks.

CDC calculates a content-derived fingerprint at each byte position and creates a boundary only when the fingerprint satisfies a cut condition. Thus, identical data regions can still produce corresponding boundaries when the surrounding file offset changes.

## 2. Rabin CDC and Gear CDC

### Rabin CDC

Rabin CDC computes a polynomial rolling hash over a sliding window. Its state can be updated incrementally as the window moves. A classic cut condition is:

```text
fingerprint % D == r
```

Here, `D` is the expected chunk size and `r` is a predefined remainder. Rabin CDC provides good deduplication, but each byte requires relatively expensive hash calculation and modulo operations.

### Gear CDC

Gear CDC maps each byte to a random 64-bit value using a table of 256 entries:

```text
fp = (fp << 1) + GearTable[dataByte]
```

This repository generates the Gear table at compile time using a fixed Mersenne prime seed, `0x1fffffffffffffff`, and SplitMix64:

```text
GearTable = SplitMix64(0x1fffffffffffffff)[0:256]
```

Each byte requires one shift, one addition, and one table lookup. The Gear hash phase is therefore faster than Rabin CDC.

The original Gear CDC approach has three main limitations:

1. Hash judgments may use a relatively small effective window, potentially reducing deduplication.
2. When hashing becomes faster, hash judgment can account for a larger fraction of the total cost.
3. Enlarging the minimum chunk size to skip cut-point checks can sacrifice deduplication quality.

## 3. FastCDC Core Techniques

### 3.1 Gear-Based Rolling Hash

FastCDC uses the Gear integer table to update the rolling fingerprint:

```text
fp = (fp << 1) + GearTable[b]
```

Definitions:

- `fp` is the rolling fingerprint.
- `b` is the current byte.
- `GearTable` maps each of the 256 byte values to a 64-bit value.
- The repository uses a fixed seed, fixed SplitMix64 mixing, and fixed table order. The table is reproducible across builds and platforms.
- The Gear table is an independent implementation of the same general idea as the paper. It does not promise identical boundaries to the paper or to another implementation.
- Existing chunk indexes must retain the same Gear table version for reusable compatibility.

Gear hashing avoids the polynomial multiplication and modulo operations used by Rabin CDC, so the hashing phase has lower cost.

The paper notes that, as hashing becomes faster, hash judgment may account for more than 60% of the remaining CDC cost. FastCDC therefore optimizes not only hashing but also cut-point judgment.

### 3.2 Hash-Judgment Optimization

FastCDC uses a bitmask instead of modulo judgment:

```text
if ((fp & mask) == 0)
{
    declare_cut_point();
}
```

The paper's main optimizations include:

- Replacing `fp % D == r` with `fp & mask == 0`, reducing comparisons and remainder state.
- Padding the mask with additional zero bits so that the effective window approaches Rabin CDC's 48-byte window.
- Using mask judgment to achieve deduplication close to Rabin CDC while reducing judgment overhead.

For an 8 KB expected chunk size, traditional Gear CDC uses a 13-bit low mask such as `0x1fff`, with an effective window of approximately 13 bytes. Rabin CDC has an effective window of approximately 48 bytes. A smaller Gear window can increase boundary collisions and reduce deduplication quality in some datasets. FastCDC's zero-padding and simplified judgment address this issue.

This repository uses sparse 64-bit masks rather than a continuous low-bit mask. Mask bit count is derived from `chunk_size_exp`, and bit positions come from `mask_bit_order`. A mask determines only whether a boundary is accepted; it does not alter the Gear rolling hash.

The repository's `17/13` strict/loose masks belong to its 32 KB transition point and its NC-2 adaptation. They are not the paper's 8 KB mask example.

### 3.3 Sub-Minimum Cut-Point Skipping

CDC systems commonly impose minimum and maximum chunk sizes:

- Minimum size: avoids extremely small chunks and excess index entries.
- Maximum size: avoids extremely large chunks.
- Expected size: controls the average chunk size.

This repository uses the fixed configuration:

```cpp
constexpr uint64_t chunk_size_min = 1024 * 16;

constexpr uint64_t chunk_size_exp = 1024 * 32;

constexpr uint64_t chunk_size_max = 1024 * 64;
```

The parameters are `constexpr` values in `fastcdc.cpp`. The base mask bit count is derived from the transition point. The implementation uses fixed NC-2 normalization:

- Strict mask: base bit count + 2
- Loose mask: base bit count - 2

Masks are generated at compile time.

Configuration constraints:

- `minimum < transition < maximum`
- The transition point is at least 8 bytes so the NC-2 loose mask has at least one bit.
- Minimum, transition, and maximum values are even, matching the two-byte rolling loop.
- The strict-mask bit count must not exceed the capacity of `mask_bit_order`.

For the current configuration:

```text
Base bit count = floor(log2(transition))
               = floor(log2(32 KB))
               = 15

Strict-mask bit count = 15 + 2 = 17
Loose-mask bit count  = 15 - 2 = 13
```

Thus, the repository uses NC-2 with a `17/13` strict/loose mask configuration.

FastCDC starts computing fingerprints from the minimum chunk boundary and skips cut-point checks below that boundary. In theory, this removes many hash judgments and may improve throughput.

The paper reports testing 2 KB and 4 KB minimum chunk sizes with an 8 KB expected size. Relative to a version without sub-minimum skipping, the reported speedups are approximately `1.25x` and `1.50x`, respectively, consistent with the estimate `1 + M / D`.

Skipping cut points can delay the boundary relative to the content and reduce deduplication quality. With only sub-minimum skipping, the ideal average chunk size is approximately the expected size plus the minimum size: `D + M`. Real hash distributions are not perfectly uniform, so observed data can vary.

### 3.4 Normalized Chunking

Normalized Chunking (NC) does not simply convert CDC into fixed-size chunking. It changes the effective mask around the expected or transition point:

- Before the transition point, use more `1` bits, making cuts harder and reducing small chunks.
- After the transition point, use fewer `1` bits, making cuts easier and limiting large chunks.

This repository fixes the normalization level at NC-2:

- Before the transition point, use the strict mask.
- After the transition point, use the loose mask.
- Strict/loose bit counts are base count `+2/-2`.

These labels describe the repository implementation. They are separate from the paper's published NC-1/NC-2/NC-3 examples for its 8 KB configuration.

### 3.5 Rolling Two Bytes at a Time

The traditional implementation processes one byte at a time:

```text
fp = (fp << 1) + GearTable[b]
```

FastCDC can roll two bytes together and evaluate the even and odd byte positions separately:

```text
fp = (fp << 2) + GearTableLS[b0]
check(fp & MaskLS)

fp += GearTable[b1]
check(fp & Mask)
```

The even-byte value uses `GearTableLS`, and the odd-byte value uses the original `GearTable`. The repository's left-shifted table is generated at compile time from `GearTable`.

This operation reduces one shift per pair of bytes and produces the same boundary decisions as byte-wise rolling. The paper reports that its two-byte optimization improves throughput by approximately 30%–40% or 40%–50%, depending on the comparison and processor environment.

---

## 4. Key Distribution Formulas

The formulas below explain the ideal theoretical distribution. They do not imply that the current 16/32/64 KB implementation follows these distributions exactly.

For expected chunk size `D`, an ideal uniformly random cut condition gives:

```text
P(X <= x) = 1 - exp(-x / D)
```

Definitions:

- `D` is the expected chunk size.
- `X` is the generated chunk length.
- Without minimum and maximum constraints, chunk lengths approximate an exponential distribution.

If sub-minimum skipping uses minimum size `M`, the remaining distribution shifts to the right:

```text
P(X <= x) = 1 - exp(-(x - M) / D), x >= M
```

Sub-minimum skipping increases average chunk size but makes boundaries less strongly content-only. The paper estimates the speedup as:

```text
speedup ≈ 1 + M / D
```

Normalized chunking uses strict and loose masks around the transition point to compress the distribution near the target range. This implementation forcibly ends a chunk at `chunk_size_max`.

## 5. Paper Experimental Conclusions

The following conclusions come from the paper's datasets and experimental environment. They have not been independently reproduced by this repository.

The paper evaluates approximately 6 TB of data, including source code, virtual-machine images, database snapshots, web snapshots, and synthetic backups across seven datasets.

Reported conclusions include:

- FastCDC is approximately 3–12 times faster than Rabin CDC.
- FastCDC deduplication is typically close to or better than Rabin CDC.
- Optimized FastCDC can be approximately 1.5 times faster than Gear CDC and 5 times faster than Rabin CDC in the paper's RDB tests.
- Rolling two bytes at a time adds further speedup.
- Larger minimum chunks can improve speed and average chunk size, but may reduce deduplication.
- NC mitigates deduplication loss caused by sub-minimum skipping.
- The paper recommends NC-2 with a 6 KB or 8 KB minimum chunk in the 8 KB expected-size configuration.
- Integration into Destor produced approximately 1.2–3.0 times higher pipeline throughput.

The main CPU benefits come from:

- Gear hashing's reduced instruction count.
- Mask-based judgment replacing modulo or remainder operations.
- Skipping sub-minimum hash judgments.
- Rolling two bytes in one loop iteration.
- Better instruction-pipeline utilization.

## 6. Repository Verification

Suggested verification steps:

1. Build the project and confirm that masks and tables compile as constants.
2. Test zero-filled, random, and repeated data.
3. Verify that non-final chunks fall between minimum and maximum constraints and that final chunks never exceed the maximum.
4. Compare two-byte rolling against a byte-wise reference implementation.
5. Insert or delete bytes and measure boundary stability and duplicate-block ratios.
6. Before changing any Gear seed, block size, or mask rule, record the old configuration because existing chunk indexes become incompatible.

Suggested metrics:

- Chunking throughput in MB/s or GB/s.
- Average chunk size.
- Chunk-size distribution.
- Deduplication ratio.
- Duplicate-block ratio after file insertion or deletion.
- Cut points and chunk count.
- Cut-point agreement with a byte-wise implementation.
- Minimum, average, and maximum chunk sizes for the 16/32/64 KB configuration.
