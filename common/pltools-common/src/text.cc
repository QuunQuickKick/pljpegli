// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include "pl/text.h"

#include <windows.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <cstdio>

namespace pl {

std::string WideToUtf8(const std::wstring& w) {
  if (w.empty()) return std::string();
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0,
                              nullptr, nullptr);
  if (n <= 0) return std::string();
  std::string out(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), n,
                      nullptr, nullptr);
  return out;
}

std::wstring Utf8ToWide(const std::string& s) {
  if (s.empty()) return std::wstring();
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  if (n <= 0) return std::wstring();
  std::wstring out(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
  return out;
}

std::wstring Trim(const std::wstring& s) {
  size_t b = 0;
  size_t e = s.size();
  while (b < e && (iswspace(s[b]) || s[b] == 0xFEFF)) ++b;
  while (e > b && iswspace(s[e - 1])) --e;
  return s.substr(b, e - b);
}

std::wstring ToLower(const std::wstring& s) {
  std::wstring out = s;
  std::transform(out.begin(), out.end(), out.begin(),
                 [](wchar_t c) { return (wchar_t)towlower(c); });
  return out;
}

bool StartsWithNoCase(const std::wstring& s, const std::wstring& prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (towlower(s[i]) != towlower(prefix[i])) return false;
  }
  return true;
}

bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix) {
  if (s.size() < suffix.size()) return false;
  size_t off = s.size() - suffix.size();
  for (size_t i = 0; i < suffix.size(); ++i) {
    if (towlower(s[off + i]) != towlower(suffix[i])) return false;
  }
  return true;
}

bool ParseBool(const std::wstring& s, bool* out) {
  std::wstring v = ToLower(Trim(s));
  if (v == L"1" || v == L"true" || v == L"yes" || v == L"on") {
    *out = true;
    return true;
  }
  if (v == L"0" || v == L"false" || v == L"no" || v == L"off") {
    *out = false;
    return true;
  }
  return false;
}

bool ParseIntRange(const std::wstring& s, int lo, int hi, int* out) {
  if (s.empty()) return false;
  wchar_t* end = nullptr;
  long v = wcstol(s.c_str(), &end, 10);
  if (end == s.c_str() || *end != 0 || v < lo || v > hi) return false;
  *out = (int)v;
  return true;
}

bool ParseFloatRange(const std::wstring& s, double lo, double hi,
                     float* out) {
  if (s.empty()) return false;
  wchar_t* end = nullptr;
  double v = wcstod(s.c_str(), &end);
  if (end == s.c_str() || *end != 0 || !(v >= lo && v <= hi)) return false;
  *out = (float)v;
  return true;
}

std::wstring HumanSize(uint64_t bytes) {
  wchar_t buf[64];
  if (bytes >= (1024ull * 1024)) {
    swprintf(buf, 64, L"%.2f MB", (double)bytes / (1024.0 * 1024.0));
  } else if (bytes >= 1024) {
    swprintf(buf, 64, L"%.1f KB", (double)bytes / 1024.0);
  } else {
    swprintf(buf, 64, L"%llu B", (unsigned long long)bytes);
  }
  return buf;
}

}  // namespace pl
