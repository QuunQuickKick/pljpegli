// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include "pl/path.h"

#include <windows.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <system_error>

#include "pl/text.h"

namespace pl {
namespace fs = std::filesystem;

std::wstring ExeDir() {
  wchar_t buf[32768];
  DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
  if (n == 0 || n >= std::size(buf)) return L".";
  return fs::path(buf).parent_path().wstring();
}

std::wstring ExpandEnv(const std::wstring& s) {
  DWORD n = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
  if (n == 0) return s;
  std::wstring out(n, L'\0');
  DWORD got = ExpandEnvironmentStringsW(s.c_str(), out.data(), n);
  if (got == 0 || got > n) return s;
  while (!out.empty() && out.back() == L'\0') out.pop_back();
  return out;
}

bool SamePath(const std::wstring& a, const std::wstring& b) {
  return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

std::wstring FullPathOf(const std::wstring& p) {
  DWORD n = GetFullPathNameW(p.c_str(), 0, nullptr, nullptr);
  if (n == 0) return p;
  std::wstring out(n, L'\0');
  DWORD got = GetFullPathNameW(p.c_str(), n, out.data(), nullptr);
  if (got == 0 || got >= n) return p;
  out.resize(got);
  return out;
}

bool PathsEquivalent(const std::wstring& a, const std::wstring& b) {
  const std::wstring fa = FullPathOf(a);
  const std::wstring fb = FullPathOf(b);
  if (SamePath(fa, fb)) return true;
  HANDLE ha = CreateFileW(a.c_str(), 0,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS,
                          nullptr);
  if (ha == INVALID_HANDLE_VALUE) return false;
  HANDLE hb = CreateFileW(b.c_str(), 0,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS,
                          nullptr);
  if (hb == INVALID_HANDLE_VALUE) {
    CloseHandle(ha);
    return false;
  }
  BY_HANDLE_FILE_INFORMATION ia = {};
  BY_HANDLE_FILE_INFORMATION ib = {};
  bool same = false;
  if (GetFileInformationByHandle(ha, &ia) &&
      GetFileInformationByHandle(hb, &ib)) {
    same = ia.dwVolumeSerialNumber == ib.dwVolumeSerialNumber &&
           ia.nFileIndexHigh == ib.nFileIndexHigh &&
           ia.nFileIndexLow == ib.nFileIndexLow;
  }
  CloseHandle(ha);
  CloseHandle(hb);
  return same;
}

bool IsValidNameSuffix(const std::wstring& s) {
  if (s.size() > 64) return false;
  for (wchar_t c : s) {
    if (c < 0x20 || c == 0x7F || c == L'\\' || c == L'/' || c == L':' ||
        c == L'*' || c == L'?' || c == L'"' || c == L'<' || c == L'>' ||
        c == L'|')
      return false;
  }
  return true;
}

std::wstring InsertCounter(const std::wstring& base, int n) {
  // Inserts "-n" before the extension (for example "a.avif" -> "a-1.avif").
  const size_t slash = base.find_last_of(L"\\/");
  const size_t dot = base.find_last_of(L'.');
  if (dot == std::wstring::npos ||
      (slash != std::wstring::npos && dot < slash)) {
    return base + L"-" + std::to_wstring(n);
  }
  return base.substr(0, dot) + L"-" + std::to_wstring(n) + base.substr(dot);
}

bool FileExists(const std::wstring& p) {
  DWORD attr = GetFileAttributesW(p.c_str());
  return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

std::vector<std::wstring> SplitSuffixList(const std::wstring& value) {
  std::vector<std::wstring> out;
  std::wstring cur;
  for (wchar_t c : value) {
    if (c == L',' || c == L';' || iswspace(c)) {
      if (!cur.empty()) {
        out.push_back(cur);
        cur.clear();
      }
    } else {
      cur.push_back(c);
    }
  }
  if (!cur.empty()) out.push_back(cur);
  return out;
}

void NormalizeSuffixes(std::vector<std::wstring>* list) {
  std::stable_sort(list->begin(), list->end(),
                   [](const std::wstring& a, const std::wstring& b) {
                     return a.size() > b.size();
                   });
}

void AddSuffixUnique(std::vector<std::wstring>* list, const std::wstring& s) {
  std::wstring lower = ToLower(s);
  for (const auto& e : *list) {
    if (ToLower(e) == lower) return;
  }
  list->push_back(s);
}

NameInfo AnalyzeName(const std::wstring& stem,
                     const std::vector<std::wstring>& temp_suffixes) {
  NameInfo info;
  std::wstring s = stem;
  // Strip any configured intermediate suffix (PhotoLab 9 writes
  // "<name>_DxO.tif"; some versions / flows use "<name>_openWith.tif"), even
  // if nested, and a trailing original extension (e.g. "IMG_0001.ARW_DxO").
  static const wchar_t* kExts[] = {
      L".arw", L".cr2", L".cr3", L".nef", L".nrw", L".orf", L".rw2",
      L".raf", L".pef", L".srw", L".dng", L".jpg", L".jpeg", L".tif",
      L".tiff", L".png", L".heic", L".heif"};
  bool changed = true;
  while (changed) {
    changed = false;
    for (const auto& suf : temp_suffixes) {
      size_t sl = suf.size();
      if (sl > 0 && s.size() > sl && EndsWithNoCase(s, suf)) {
        info.is_temp = true;
        s.resize(s.size() - sl);
        changed = true;
        for (const wchar_t* ext : kExts) {
          size_t el = wcslen(ext);
          if (s.size() > el && EndsWithNoCase(s, ext)) {
            s.resize(s.size() - el);
            break;
          }
        }
        break;
      }
    }
  }
  info.base_stem = s;
  return info;
}

std::wstring ChooseOutputPath(const std::wstring& input,
                              const std::wstring& outdir,
                              const std::wstring& suffix,
                              const std::wstring& extension,
                              const std::wstring& fallback_suffix,
                              const std::vector<std::wstring>& temp_suffixes) {
  fs::path in(input);
  fs::path dir = outdir.empty() ? in.parent_path() : fs::path(outdir);
  NameInfo ni = AnalyzeName(in.stem().wstring(), temp_suffixes);
  std::wstring stem = ni.base_stem + suffix;
  if (stem.empty()) stem = in.stem().wstring() + fallback_suffix;
  std::wstring candidate = (dir / (stem + extension)).wstring();
  // Never pick the input file itself (covers relative paths, "."/".." and
  // symlinks/hard links pointing at the input).
  if (PathsEquivalent(candidate, input)) {
    candidate =
        (dir / (stem + fallback_suffix + extension)).wstring();
  }
  return candidate;
}

}  // namespace pl
