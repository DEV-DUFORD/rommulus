#pragma once

#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>

namespace rommpsp {

using PagedLzmaProgressFn = std::function<bool(int64_t bytesWritten)>;

// Low-RAM streaming LZMA / LZMA2 decoder with a hybrid 4 MB hot RAM ring + 2 MB SD-file page cache.
// Decodes arbitrarily large dictionaries (e.g. LZMA2:24 = 16 MB, LZMA2:25 = 32 MB for GBA .7z ROMs)
// using only ~6.2 MB peak RAM — ideal for PlayStation Portable's 16 MB main memory!
bool decodeLzma2PagedToFile(
    FILE* inFile,
    uint64_t packSize,
    uint64_t uncompSize,
    const std::string& outPath,
    const PagedLzmaProgressFn& progress,
    std::string& errorOut
);

bool decodeLzma1PagedToFile(
    FILE* inFile,
    uint64_t packSize,
    uint64_t uncompSize,
    const uint8_t props5[5],
    const std::string& outPath,
    const PagedLzmaProgressFn& progress,
    std::string& errorOut
);

} // namespace rommpsp
