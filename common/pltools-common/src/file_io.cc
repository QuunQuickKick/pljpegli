// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include "pl/file_io.h"

#include <windows.h>

#include <algorithm>
#include <cstring>

#include "pl/text.h"

namespace pl {
namespace {

// Shared read loop. Returns false when a read fails or ends early.
bool ReadExact(HANDLE h, uint8_t* data, size_t size) {
  size_t done = 0;
  while (done < size) {
    DWORD chunk = (DWORD)std::min<size_t>(size - done, 1u << 24);
    DWORD read = 0;
    if (!ReadFile(h, data + done, chunk, &read, nullptr) || read == 0)
      return false;
    done += read;
  }
  return true;
}

HANDLE OpenForRead(const std::wstring& path) {
  return CreateFileW(path.c_str(), GENERIC_READ,
                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
}

}  // namespace

bool ReadWholeFile(const std::wstring& path, std::vector<uint8_t>* data,
                   size_t max_size) {
  HANDLE h = OpenForRead(path);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size;
  if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 ||
      (uint64_t)size.QuadPart > max_size) {
    CloseHandle(h);
    return false;
  }
  data->resize((size_t)size.QuadPart);
  const bool ok = ReadExact(h, data->data(), data->size());
  CloseHandle(h);
  if (!ok) data->clear();
  return ok;
}

bool ReadFilePrefix(const std::wstring& path, size_t max_size,
                    std::vector<uint8_t>* data) {
  data->clear();
  HANDLE h = OpenForRead(path);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size;
  if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0) {
    CloseHandle(h);
    return false;
  }
  uint64_t want = (uint64_t)size.QuadPart;
  if (want > max_size) want = max_size;
  data->resize((size_t)want);
  const bool ok = ReadExact(h, data->data(), data->size());
  CloseHandle(h);
  if (!ok) data->clear();
  return ok;
}

bool ReadFileRange(const std::wstring& path, uint64_t offset, size_t size,
                   std::vector<uint8_t>* data) {
  data->clear();
  if (size == 0) return true;
  if (size > (size_t)0xFFFFFFFFull) return false;
  HANDLE h = OpenForRead(path);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER pos;
  pos.QuadPart = (LONGLONG)offset;
  if (!SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) {
    CloseHandle(h);
    return false;
  }
  data->resize(size);
  const bool ok = ReadExact(h, data->data(), data->size());
  CloseHandle(h);
  if (!ok) data->clear();
  return ok;
}

std::wstring ReadTextFile(const std::wstring& path, bool* ok) {
  *ok = false;
  HANDLE h = OpenForRead(path);
  if (h == INVALID_HANDLE_VALUE) return L"";
  LARGE_INTEGER size;
  if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 ||
      size.QuadPart > (8 << 20)) {
    CloseHandle(h);
    return L"";
  }
  std::string bytes((size_t)size.QuadPart, '\0');
  const bool read_ok = ReadExact(h, (uint8_t*)bytes.data(), bytes.size());
  CloseHandle(h);
  if (!read_ok) return L"";
  *ok = true;
  if (bytes.size() >= 2 && (uint8_t)bytes[0] == 0xFF &&
      (uint8_t)bytes[1] == 0xFE) {
    std::wstring w((bytes.size() - 2) / 2, L'\0');
    memcpy(w.data(), bytes.data() + 2, w.size() * 2);
    return w;
  }
  if (bytes.size() >= 3 && (uint8_t)bytes[0] == 0xEF &&
      (uint8_t)bytes[1] == 0xBB && (uint8_t)bytes[2] == 0xBF) {
    bytes.erase(0, 3);
  }
  return Utf8ToWide(bytes);
}

}  // namespace pl
