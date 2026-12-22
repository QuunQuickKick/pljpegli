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
// failure.
bool EncodeJpegli(const DecodedImage& img, const EncodeOptions& opt,
                  std::vector<uint8_t>* out, std::string* err);

}  // namespace pl
