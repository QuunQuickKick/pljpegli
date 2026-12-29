// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Small string and numeric parsing helpers shared by pltools front-ends.
#pragma once

#include <cstdint>
#include <string>

namespace pl {

std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);
std::wstring Trim(const std::wstring& s);
std::wstring ToLower(const std::wstring& s);
bool StartsWithNoCase(const std::wstring& s, const std::wstring& prefix);
bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix);
bool ParseBool(const std::wstring& s, bool* out);
bool ParseIntRange(const std::wstring& s, int lo, int hi, int* out);
bool ParseFloatRange(const std::wstring& s, double lo, double hi, float* out);

// Formats a byte count as "N B", "N.N KB" or "N.NN MB".
std::wstring HumanSize(uint64_t bytes);

}  // namespace pl
