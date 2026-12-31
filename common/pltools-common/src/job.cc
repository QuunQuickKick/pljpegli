// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include "pl/job.h"

#include <windows.h>

#include <cwchar>

#include "pl/path.h"

namespace pl {

bool OutputReservations::ReadIdentity(const std::wstring& path, Identity* out) {
  HANDLE h = CreateFileW(path.c_str(), 0,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS,
                         nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  BY_HANDLE_FILE_INFORMATION info = {};
  const bool ok = GetFileInformationByHandle(h, &info) != 0;
  CloseHandle(h);
  if (!ok) return false;
  out->volume = info.dwVolumeSerialNumber;
  out->index_high = info.nFileIndexHigh;
  out->index_low = info.nFileIndexLow;
  return true;
}

bool OutputReservations::SameIdentity(const Identity& a, const Identity& b) {
  return a.volume == b.volume && a.index_high == b.index_high &&
         a.index_low == b.index_low;
}

OutputReservations::OutputReservations(
    const std::vector<std::wstring>& inputs) {
  for (const auto& path : inputs) Add(path);
}

void OutputReservations::Add(const std::wstring& path) {
  Entry entry;
  entry.full_path = FullPathOf(path);
  entry.has_identity = ReadIdentity(path, &entry.identity);
  std::lock_guard<std::mutex> lock(mutex_);
  for (const auto& existing : entries_) {
    if (_wcsicmp(existing.full_path.c_str(), entry.full_path.c_str()) == 0)
      return;
    if (existing.has_identity && entry.has_identity &&
        SameIdentity(existing.identity, entry.identity))
      return;
  }
  entries_.push_back(std::move(entry));
}

bool OutputReservations::Contains(const std::wstring& path) const {
  const std::wstring full = FullPathOf(path);
  Identity identity;
  const bool has_identity = ReadIdentity(path, &identity);
  std::lock_guard<std::mutex> lock(mutex_);
  for (const auto& entry : entries_) {
    if (_wcsicmp(entry.full_path.c_str(), full.c_str()) == 0) return true;
    if (has_identity && entry.has_identity &&
        SameIdentity(entry.identity, identity))
      return true;
  }
  return false;
}

size_t OutputReservations::size() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return entries_.size();
}

}  // namespace pl
