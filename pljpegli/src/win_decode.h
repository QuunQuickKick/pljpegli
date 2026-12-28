// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// WIC based image decoding for pljpegli (TIFF/PNG/JPEG/BMP/...).
#pragma once

#include <windows.h>
#include <wincodec.h>

#include <string>
#include <vector>

#include "common.h"

namespace pl {

// Decodes the first frame of `path` into a tightly packed 8-bit or 16-bit
// RGB (or grayscale) buffer, and extracts the ICC profile and EXIF/XMP
// metadata. Non-fatal metadata issues (skipped oversized or unsupported
// XMP, Extended XMP ignored, ...) are appended to `warnings` when non-null.
// On failure returns false and fills `err`.
bool DecodeImageWithWic(IWICImagingFactory* factory, const std::wstring& path,
                        DecodedImage* out, std::wstring* err,
                        std::vector<std::string>* warnings = nullptr);

}  // namespace pl
