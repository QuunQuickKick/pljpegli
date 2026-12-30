// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Shared helpers for pljpegli (PhotoLab + jpegli wrapper).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Generic helpers, file limits and wide/UTF-8 conversions come from the
// canonical pltools common core.
#include "pl/file_io.h"
#include "pl/text.h"

namespace pl {

// Maximum XMP packet size that fits into one JPEG APP1 segment. The segment
// payload is "http://ns.adobe.com/xap/1.0/\0" (29 bytes) + the XMP packet and
// must not exceed 65533 bytes.
constexpr size_t kMaxJpegXmpBytes = 65533u - 29u;

struct DecodedImage {
  uint32_t width = 0;
  uint32_t height = 0;
  bool is_16bit = false;
  int channels = 3;  // 3 = RGB, 1 = grayscale
  std::vector<uint8_t> pixels;  // tightly packed rows, native endian
  std::vector<uint8_t> icc;     // raw ICC profile bytes (may be empty)
  std::vector<uint8_t> exif;    // APP1 payload including "Exif\0\0" (may be empty)
  std::vector<uint8_t> xmp;     // raw XMP packet bytes (may be empty)
  // Raw Extended XMP APP1 payloads from a JPEG input (namespace + GUID +
  // length + offset + chunk). Written back verbatim after the main XMP marker.
  std::vector<std::vector<uint8_t>> xmp_extended;
  std::vector<uint8_t> iptc;    // raw IPTC-NAA (IIM) dataset (may be empty)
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
  bool keep_iptc = true;
};

}  // namespace pl
