// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Internal bounded random-access reader for metadata scanning. It lets the
// JPEG/PNG metadata parsers read only marker/chunk headers and relevant
// payloads instead of loading the whole 64 MiB prefix into memory.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace pl {
namespace internal {

class MetadataReader {
 public:
  MetadataReader() = default;
  ~MetadataReader() { Close(); }
  MetadataReader(const MetadataReader&) = delete;
  MetadataReader& operator=(const MetadataReader&) = delete;

  bool Open(const std::wstring& path, uint64_t limit) {
    Close();
    h_ = CreateFileW(path.c_str(), GENERIC_READ,
                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h_ == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    if (!GetFileSizeEx(h_, &size) || size.QuadPart < 0) {
      Close();
      return false;
    }
    size_ = std::min<uint64_t>((uint64_t)size.QuadPart, limit);
    return true;
  }

  uint64_t size() const { return size_; }

  bool ReadAt(uint64_t offset, void* dst, size_t bytes) const {
    if (bytes == 0) return true;
    if (offset > size_ || (uint64_t)bytes > size_ - offset) return false;
    if (offset > (uint64_t)0x7FFFFFFFFFFFFFFFull) return false;
    LARGE_INTEGER pos;
    pos.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(h_, pos, nullptr, FILE_BEGIN)) return false;
    size_t done = 0;
    while (done < bytes) {
      DWORD chunk = (DWORD)std::min<size_t>(bytes - done, 1u << 24);
      DWORD got = 0;
      if (!ReadFile(h_, (uint8_t*)dst + done, chunk, &got, nullptr) ||
          got == 0) {
        return false;
      }
      done += got;
    }
    return true;
  }

  bool ReadByte(uint64_t offset, uint8_t* out) const {
    return ReadAt(offset, out, 1);
  }

  bool ReadVector(uint64_t offset, size_t bytes,
                  std::vector<uint8_t>* out) const {
    out->resize(bytes);
    if (!ReadAt(offset, out->data(), bytes)) {
      out->clear();
      return false;
    }
    return true;
  }

 private:
  void Close() {
    if (h_ != INVALID_HANDLE_VALUE) {
      CloseHandle(h_);
      h_ = INVALID_HANDLE_VALUE;
    }
    size_ = 0;
  }

  HANDLE h_ = INVALID_HANDLE_VALUE;
  uint64_t size_ = 0;
};

}  // namespace internal
}  // namespace pl
