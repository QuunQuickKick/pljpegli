// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// File reading helpers and shared metadata size limits.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pl {

// Maximum ICC profile size accepted from source files (about 16 MiB, the
// same upper bound used by all pltools front-ends).
constexpr size_t kMaxIccBytes = 255u * (65533u - 12u - 2u);

// Maximum XMP packet size that is read from source files or embedded in an
// output file. Larger packets are skipped with a warning.
constexpr size_t kMaxXmpBytes = 16u << 20;  // 16 MiB

// Reads the whole file when it is not larger than `max_size` bytes.
bool ReadWholeFile(const std::wstring& path, std::vector<uint8_t>* data,
                   size_t max_size);

// Reads at most `max_size` bytes from the beginning of the file. Useful for
// scanning JPEG/PNG headers without loading multi-hundred-megabyte files.
bool ReadFilePrefix(const std::wstring& path, size_t max_size,
                    std::vector<uint8_t>* data);

// Reads exactly `size` bytes at `offset` from the file. Returns false on any
// I/O error or if the file does not contain the full range.
bool ReadFileRange(const std::wstring& path, uint64_t offset, size_t size,
                   std::vector<uint8_t>* data);

// Reads a small UTF-8 (with or without BOM) or UTF-16LE (with BOM) text file
// of at most 8 MiB into a wide string.
std::wstring ReadTextFile(const std::wstring& path, bool* ok);

}  // namespace pl
