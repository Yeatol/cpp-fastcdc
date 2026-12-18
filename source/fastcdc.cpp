/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Copyright (c) 2026 Yeatol
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this
 *    list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice,
 *    this list of conditions and the following disclaimer in the documentation
 *    and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
 * CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "fastcdc.h"

#include <bit>
#include <array>
#include <stdint.h>

constexpr uint64_t chunk_size_min = 1024 * 16;

constexpr uint64_t chunk_size_exp = 1024 * 32;

constexpr uint64_t chunk_size_max = 1024 * 64;

constexpr uint32_t mask_bits = std::bit_width(chunk_size_exp) - 1;

constexpr std::array<uint32_t, 48> mask_bit_order =
{
    16, 17, 20, 22, 24, 25, 40, 43, 44, 46, 47,
    36, 37, 38, 39,
    18, 19, 21, 23, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35,
    41, 42, 45,
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
};

constexpr uint64_t sparse_mask(uint32_t bit_count)
{
    uint64_t mask = 0;

    for (uint32_t index = 0; index < bit_count; ++index)
    {
        mask |= uint64_t { 1 } << mask_bit_order[index];
    }

    return mask;
}

constexpr uint64_t strict_mask = sparse_mask(mask_bits + 2);

constexpr uint64_t loose_mask = sparse_mask(mask_bits - 2);

constexpr std::array<uint64_t, 256> gear_table = [] {
    uint64_t state = 0x1fffffffffffffff;

    std::array<uint64_t, 256> table;

    for (uint64_t& value : table)
    {
        state += 0x9e3779b97f4a7c15;
        value = state;
        value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9;
        value = (value ^ (value >> 27)) * 0x94d049bb133111eb;
        value ^= value >> 31;
    }

    return table;
}();

constexpr std::array<uint64_t, 256> gear_table_left_shift = [] {
    std::array<uint64_t, 256> table;

    for (size_t index = 0; index < table.size(); ++index)
    {
        table[index] = gear_table[index] << 1;
    }

    return table;
}();

uint64_t fastcdc(const void* data, uint64_t size)
{
    if (size < chunk_size_max)
    {
        return size;
    }

    uint64_t fingerprint = 0;

    uint64_t offset = chunk_size_min;

    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data);

    while (offset < chunk_size_exp)
    {
        fingerprint = (fingerprint << 2) + gear_table_left_shift[bytes[offset]];

        if ((fingerprint & (strict_mask << 1)) == 0)
        {
            return offset;
        }

        fingerprint += gear_table[bytes[offset + 1]];

        if ((fingerprint & strict_mask) == 0)
        {
            return offset + 1;
        }

        offset += 2;
    }

    while (offset < chunk_size_max)
    {
        fingerprint = (fingerprint << 2) + gear_table_left_shift[bytes[offset]];

        if ((fingerprint & (loose_mask << 1)) == 0)
        {
            return offset;
        }

        fingerprint += gear_table[bytes[offset + 1]];

        if ((fingerprint & loose_mask) == 0)
        {
            return offset + 1;
        }

        offset += 2;
    }

    return chunk_size_max;
}