// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Minimal zlib/DEFLATE decoder used for compressed PNG iTXt chunks.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pl {
namespace internal {

enum class ZlibStatus {
  kOk,
  kMalformed,
  kTooLarge,
};

// Inflates a zlib-wrapped DEFLATE stream. Output is limited to max_output
// bytes; kTooLarge is returned as soon as the limit would be exceeded.
ZlibStatus InflateZlib(const uint8_t* data, size_t size, size_t max_output,
                       std::vector<uint8_t>* out);

}  // namespace internal
}  // namespace pl
