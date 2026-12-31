// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include "pl/wic.h"

#include <cstdint>
#include <cstring>
#include <vector>

#include "metadata_reader.h"
#include "pl/file_io.h"

namespace pl {

bool IsWicGrayPixelFormat(const WICPixelFormatGUID& format) {
  return format == GUID_WICPixelFormat2bppGray ||
         format == GUID_WICPixelFormat4bppGray ||
         format == GUID_WICPixelFormat8bppGray ||
         format == GUID_WICPixelFormat16bppGray ||
         format == GUID_WICPixelFormat16bppGrayFixedPoint ||
         format == GUID_WICPixelFormat16bppGrayHalf ||
         format == GUID_WICPixelFormat32bppGrayFloat ||
         format == GUID_WICPixelFormat32bppGrayFixedPoint;
}

bool IsWicDeepPixelFormat(const WICPixelFormatGUID& format) {
  return format == GUID_WICPixelFormat16bppGray ||
         format == GUID_WICPixelFormat16bppGrayFixedPoint ||
         format == GUID_WICPixelFormat16bppGrayHalf ||
         format == GUID_WICPixelFormat32bppGrayFloat ||
         format == GUID_WICPixelFormat32bppGrayFixedPoint ||
         format == GUID_WICPixelFormat48bppRGB ||
         format == GUID_WICPixelFormat48bppBGR ||
         format == GUID_WICPixelFormat48bppRGBFixedPoint ||
         format == GUID_WICPixelFormat48bppBGRFixedPoint ||
         format == GUID_WICPixelFormat48bppRGBHalf ||
         format == GUID_WICPixelFormat64bppRGB ||
         format == GUID_WICPixelFormat64bppRGBA ||
         format == GUID_WICPixelFormat64bppBGRA ||
         format == GUID_WICPixelFormat64bppPRGBA ||
         format == GUID_WICPixelFormat64bppPBGRA ||
         format == GUID_WICPixelFormat64bppRGBAFixedPoint ||
         format == GUID_WICPixelFormat64bppBGRAFixedPoint ||
         format == GUID_WICPixelFormat64bppRGBAHalf ||
         format == GUID_WICPixelFormat64bppPRGBAHalf ||
         format == GUID_WICPixelFormat64bppRGBFixedPoint ||
         format == GUID_WICPixelFormat64bppRGBHalf ||
         format == GUID_WICPixelFormat128bppRGBAFloat ||
         format == GUID_WICPixelFormat128bppRGBFloat ||
         format == GUID_WICPixelFormat128bppPRGBAFloat ||
         format == GUID_WICPixelFormat128bppRGBAFixedPoint ||
         format == GUID_WICPixelFormat128bppRGBFixedPoint ||
         format == GUID_WICPixelFormat32bppBGR101010 ||
         format == GUID_WICPixelFormat32bppRGBA1010102 ||
         format == GUID_WICPixelFormat32bppRGBA1010102XR ||
         format == GUID_WICPixelFormat32bppR10G10B10A2 ||
         format == GUID_WICPixelFormat32bppR10G10B10A2HDR10;
}

namespace {

uint16_t Read16(const uint8_t* p, bool little_endian) {
  if (little_endian) return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
  return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

uint32_t Read32(const uint8_t* p, bool little_endian) {
  if (little_endian) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
  }
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | p[3];
}

}  // namespace

WicGrayscaleHint ProbeWicGrayscaleHint(const std::wstring& path) {
  internal::MetadataReader reader;
  if (!reader.Open(path, UINT64_MAX)) return WicGrayscaleHint::kUnknown;
  uint8_t head[8] = {};
  if (!reader.ReadAt(0, head, sizeof(head))) return WicGrayscaleHint::kUnknown;

  static const uint8_t kPngSignature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  if (std::memcmp(head, kPngSignature, 8) == 0) {
    uint8_t png[33] = {};
    if (!reader.ReadAt(0, png, sizeof(png)) ||
        std::memcmp(png + 12, "IHDR", 4) != 0) {
      return WicGrayscaleHint::kUnknown;
    }
    // PNG IHDR color type is byte 25: 0 = gray, 2 = RGB, 3 = palette,
    // 4 = gray+alpha, 6 = RGBA.
    switch (png[25]) {
      case 0:
      case 4:
        return WicGrayscaleHint::kGray;
      case 2:
      case 3:
      case 6:
        return WicGrayscaleHint::kColor;
      default:
        return WicGrayscaleHint::kUnknown;
    }
  }

  bool little_endian = false;
  if (head[0] == 'I' && head[1] == 'I') {
    little_endian = true;
  } else if (!(head[0] == 'M' && head[1] == 'M')) {
    return WicGrayscaleHint::kUnknown;
  }
  if (Read16(head + 2, little_endian) != 42)
    return WicGrayscaleHint::kUnknown;  // not a classic TIFF

  const uint32_t ifd0 = Read32(head + 4, little_endian);
  if (ifd0 < 8) return WicGrayscaleHint::kUnknown;
  uint8_t count_buf[2] = {};
  if (!reader.ReadAt(ifd0, count_buf, sizeof(count_buf))) {
    return WicGrayscaleHint::kUnknown;
  }
  const uint32_t count = Read16(count_buf, little_endian);
  if (count == 0 || count > 4096) return WicGrayscaleHint::kUnknown;
  std::vector<uint8_t> entries((size_t)count * 12);
  if (!reader.ReadAt((uint64_t)ifd0 + 2, entries.data(), entries.size())) {
    return WicGrayscaleHint::kUnknown;
  }
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* e = entries.data() + (size_t)i * 12;
    if (Read16(e, little_endian) != 262) continue;  // PhotometricInterpretation
    if (Read16(e + 2, little_endian) != 3 ||  // SHORT
        Read32(e + 4, little_endian) < 1) {
      return WicGrayscaleHint::kUnknown;
    }
    // The first value is stored inline in the value-offset field.
    const uint16_t photometric = Read16(e + 8, little_endian);
    if (photometric == 0 || photometric == 1)  // WhiteIsZero / BlackIsZero
      return WicGrayscaleHint::kGray;
    if (photometric == 2 || photometric == 3 || photometric == 5 ||
        photometric == 6 || photometric == 8) {
      return WicGrayscaleHint::kColor;
    }
    return WicGrayscaleHint::kUnknown;
  }
  return WicGrayscaleHint::kUnknown;
}

}  // namespace pl
