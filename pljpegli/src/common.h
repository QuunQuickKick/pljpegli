// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Shared helpers for pljpegli (PhotoLab + jpegli wrapper).
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pl {

// Maximum ICC profile size that fits into 255 JPEG APP2 ICC_PROFILE markers
// (jpegli's marker payload limit is 65533 bytes including the 12-byte
// signature and 2-byte sequence number).
constexpr size_t kMaxIccBytes = 255u * (65533u - 12u - 2u);

// Maximum XMP packet size that fits into one JPEG APP1 segment. The segment
// payload is "http://ns.adobe.com/xap/1.0/\0" (29 bytes) + the XMP packet and
// must not exceed 65533 bytes.
constexpr size_t kMaxJpegXmpBytes = 65533u - 29u;

// Maximum XMP packet size accepted from source files (larger packets are
// skipped with a warning).
constexpr size_t kMaxXmpBytes = 16u << 20;  // 16 MiB

struct DecodedImage {
  uint32_t width = 0;
  uint32_t height = 0;
  bool is_16bit = false;
  int channels = 3;  // 3 = RGB, 1 = grayscale
  std::vector<uint8_t> pixels;  // tightly packed rows, native endian
  std::vector<uint8_t> icc;     // raw ICC profile bytes (may be empty)
  std::vector<uint8_t> exif;    // APP1 payload including "Exif\0\0" (may be empty)
  std::vector<uint8_t> xmp;     // raw XMP packet bytes (may be empty)
  std::wstring format;          // human readable, e.g. "TIFF 16-bit RGB"
};

struct EncodeOptions {
  bool use_quality = false;  // true: use `quality`, false: use `distance`
  int quality = 90;
  float distance = 1.0f;
  std::string chroma = "444";  // 444 | 440 | 422 | 420
  int progressive = 2;         // 0..2
  bool adaptive_quant = true;
  bool keep_exif = true;
  bool keep_icc = true;
  bool keep_xmp = true;
};

std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);
std::wstring Trim(const std::wstring& s);
std::wstring ToLower(const std::wstring& s);
bool StartsWithNoCase(const std::wstring& s, const std::wstring& prefix);
bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix);
bool ParseBool(const std::wstring& s, bool* out);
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

}  // namespace pl
