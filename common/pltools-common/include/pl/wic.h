// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Shared WIC pixel-format classification and source-header hints used by the
// pltools WIC decoders.
#pragma once

#include <windows.h>
#include <wincodec.h>

#include <string>

namespace pl {

// True for WIC pixel formats that carry a single grayscale channel.
bool IsWicGrayPixelFormat(const WICPixelFormatGUID& format);

// True for WIC pixel formats with more than 8 bits per channel. The list is a
// superset of the formats returned by the Windows TIFF/PNG/JPEG decoders and
// includes BGR/BGRA and packed 10-bit variants so a new decoder output does not
// silently fall back to 8-bit RGB.
bool IsWicDeepPixelFormat(const WICPixelFormatGUID& format);

enum class WicGrayscaleHint {
  kUnknown,
  kGray,
  kColor,
};

// Reads only the container header (PNG IHDR or classic TIFF IFD0) and reports
// whether the source stores grayscale samples. This preserves grayscale
// classification even when WIC exposes gray+alpha input as RGBA.
WicGrayscaleHint ProbeWicGrayscaleHint(const std::wstring& path);

}  // namespace pl
