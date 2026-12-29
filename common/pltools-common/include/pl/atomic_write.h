// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Atomic output write with a unique temporary file and retry on transient
// locks.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pl {

enum class WriteResult { kOk, kExists, kBusy, kError };

// Writes `data` to a uniquely named temporary file next to `path`, flushes it
// and moves it into place with MoveFileExW.
//  - overwrite=false returns kExists when the destination already exists.
//  - overwrite=true returns kBusy when an existing destination cannot be
//    replaced because it is open elsewhere or read-only; the caller can then
//    choose a fallback name without disturbing the existing file.
//  - kError fills `err` with an English diagnostic.
WriteResult WriteFileAtomic(const std::wstring& path,
                            const std::vector<uint8_t>& data, bool overwrite,
                            std::wstring* err);

}  // namespace pl
