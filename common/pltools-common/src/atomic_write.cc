// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include "pl/atomic_write.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <system_error>

namespace pl {
namespace {

std::wstring RandomToken() {
  GUID g = {};
  if (SUCCEEDED(CoCreateGuid(&g))) {
    wchar_t buf[64];
    swprintf(buf, 64,
             L"%08lX%04X%04X%02X%02X%02X%02X%02X%02X%02X%02X",
             (unsigned long)g.Data1, (unsigned)g.Data2, (unsigned)g.Data3,
             g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4],
             g.Data4[5], g.Data4[6], g.Data4[7]);
    return buf;
  }
  return std::to_wstring(GetCurrentProcessId()) + L"-" +
         std::to_wstring(GetTickCount64());
}

}  // namespace

WriteResult WriteFileAtomic(const std::wstring& path,
                            const std::vector<uint8_t>& data, bool overwrite,
                            std::wstring* err) {
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path parent = fs::path(path).parent_path();
  if (!parent.empty() && !fs::exists(parent, ec)) {
    fs::create_directories(parent, ec);
    if (ec) {
      *err = L"cannot create output directory " + parent.wstring();
      return WriteResult::kError;
    }
  }

  // Unpredictable temporary name created with CREATE_NEW (never follows or
  // truncates a pre-existing file/symlink at the temporary path).
  std::wstring tmp;
  HANDLE h = INVALID_HANDLE_VALUE;
  for (int attempt = 0; attempt < 8; ++attempt) {
    tmp = path + L".tmp-" + RandomToken();
    h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) break;
    DWORD e = GetLastError();
    if (e != ERROR_FILE_EXISTS && e != ERROR_ALREADY_EXISTS) {
      *err = L"cannot create temporary output file (error " +
             std::to_wstring(e) + L")";
      return WriteResult::kError;
    }
  }
  if (h == INVALID_HANDLE_VALUE) {
    *err = L"cannot create temporary output file";
    return WriteResult::kError;
  }

  size_t done = 0;
  bool ok = true;
  while (done < data.size()) {
    DWORD chunk = (DWORD)std::min<size_t>(data.size() - done, 1u << 24);
    DWORD written = 0;
    if (!WriteFile(h, data.data() + done, chunk, &written, nullptr) ||
        written == 0) {
      ok = false;
      break;
    }
    done += written;
  }
  if (ok) FlushFileBuffers(h);  // best effort durability before the rename
  CloseHandle(h);
  if (!ok) {
    DeleteFileW(tmp.c_str());
    *err = L"failed while writing the output file";
    return WriteResult::kError;
  }
  DWORD flags = MOVEFILE_WRITE_THROUGH;
  if (overwrite) flags |= MOVEFILE_REPLACE_EXISTING;
  DWORD e = 0;
  bool moved = false;
  // Retry briefly for transient locks (antivirus, indexer, sync client).
  for (int attempt = 0; attempt < 4; ++attempt) {
    if (MoveFileExW(tmp.c_str(), path.c_str(), flags)) {
      moved = true;
      break;
    }
    e = GetLastError();
    const bool transient = (e == ERROR_ACCESS_DENIED ||
                            e == ERROR_SHARING_VIOLATION ||
                            e == ERROR_LOCK_VIOLATION);
    if (!transient || attempt == 3) break;
    Sleep(60);
  }
  if (!moved) {
    DeleteFileW(tmp.c_str());
    if (!overwrite && (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS))
      return WriteResult::kExists;
    const bool busy_error = (e == ERROR_ACCESS_DENIED ||
                             e == ERROR_SHARING_VIOLATION ||
                             e == ERROR_LOCK_VIOLATION);
    const bool dest_exists =
        GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (busy_error && dest_exists) {
      // Another process may hold the existing output open without delete
      // sharing (or it is read-only). Caller can fall back to a unique name.
      return overwrite ? WriteResult::kBusy : WriteResult::kExists;
    }
    *err = L"cannot move output file into place (error " +
           std::to_wstring(e) + L")";
    return WriteResult::kError;
  }
  return WriteResult::kOk;
}

}  // namespace pl
