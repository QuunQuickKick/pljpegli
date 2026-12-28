// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// jpegli encoding for pljpegli.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "common.h"

namespace pl {

// Encodes `img` as a JPEG using libjpegli. Returns false and fills `err` on
// failure. Non-fatal issues (for example an oversized XMP packet that was
// skipped) are appended to `warnings` when non-null.
bool EncodeJpegli(const DecodedImage& img, const EncodeOptions& opt,
                  std::vector<uint8_t>* out, std::string* err,
                  std::vector<std::string>* warnings = nullptr);

}  // namespace pl
