#include "fastcdc.h"

#include <span>
#include <print>
#include <array>
#include <fstream>
#include <stdint.h>
#include <algorithm>
#include <filesystem>

static uint64_t file_size(const char* path)
{
    std::error_code error;

    uintmax_t size = std::filesystem::file_size(path, error);

    if (error) return 0;

    return static_cast<uint64_t>(size);
}

static uint64_t read_file(const char* path, uint64_t offset, std::span<char> buffer)
{
    std::ifstream file(path, std::ios::binary);

    if (!file) return 0;

    file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);

    if (!file) return 0;

    file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));

    return static_cast<uint64_t>(file.gcount());
}

int main(int argc, char* argv[])
{
    if (argc != 2) return 0;

    const char* path = argv[1];

    uint64_t size = file_size(path);

    if (size == 0) return 1;

    std::array<char, 1024 * 64> buffer;

    uint64_t offset = 0;

    while (offset < size)
    {
        uint64_t bytes = read_file(path, offset, buffer);

        if (bytes == 0) break;

        uint64_t chunk_size = fastcdc(buffer.data(), bytes);

        offset += chunk_size;

        std::println("{:<6}{}/{}", chunk_size, offset, size);
    }

    return 0;
}