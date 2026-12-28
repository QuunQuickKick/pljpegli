// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include "common.h"

#include <algorithm>
#include <cwctype>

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

bool ReadWholeFile(const std::wstring& path, std::vector<uint8_t>* data,
                   size_t max_size) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size;
  if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 ||
      (uint64_t)size.QuadPart > max_size) {
    CloseHandle(h);
    return false;
  }
  data->resize((size_t)size.QuadPart);
  size_t done = 0;
  while (done < data->size()) {
    DWORD chunk = (DWORD)std::min<size_t>(data->size() - done, 1u << 24);
    DWORD read = 0;
    if (!ReadFile(h, data->data() + done, chunk, &read, nullptr) || read == 0) {
      CloseHandle(h);
      return false;
    }
    done += read;
  }
  CloseHandle(h);
  return true;
}

bool ReadFilePrefix(const std::wstring& path, size_t max_size,
                    std::vector<uint8_t>* data) {
  data->clear();
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size;
  if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0) {
    CloseHandle(h);
    return false;
  }
  uint64_t want = (uint64_t)size.QuadPart;
  if (want > max_size) want = max_size;
  data->resize((size_t)want);
  size_t done = 0;
  while (done < data->size()) {
    DWORD chunk = (DWORD)std::min<size_t>(data->size() - done, 1u << 24);
    DWORD read = 0;
    if (!ReadFile(h, data->data() + done, chunk, &read, nullptr) || read == 0) {
      CloseHandle(h);
      data->clear();
      return false;
    }
    done += read;
  }
  CloseHandle(h);
  return true;
}

bool ReadFileRange(const std::wstring& path, uint64_t offset, size_t size,
                   std::vector<uint8_t>* data) {
  data->clear();
  if (size == 0) return true;
  if (size > (size_t)0xFFFFFFFFull) return false;
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER pos;
  pos.QuadPart = (LONGLONG)offset;
  if (!SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) {
    CloseHandle(h);
    return false;
  }
  data->resize(size);
  size_t done = 0;
  while (done < data->size()) {
    DWORD chunk = (DWORD)std::min<size_t>(data->size() - done, 1u << 24);
    DWORD read = 0;
    if (!ReadFile(h, data->data() + done, chunk, &read, nullptr) || read == 0) {
      CloseHandle(h);
      data->clear();
      return false;
    }
    done += read;
  }
  CloseHandle(h);
  return true;
}

}  // namespace pl
