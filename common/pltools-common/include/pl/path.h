// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Path, output-name and PhotoLab intermediate-file helpers.
#pragma once

#include <string>
#include <vector>

namespace pl {

// Directory containing the running executable.
std::wstring ExeDir();

// Expands %VAR% references; returns the input unchanged on failure.
std::wstring ExpandEnv(const std::wstring& s);

// Case-insensitive comparison of two path strings as written.
bool SamePath(const std::wstring& a, const std::wstring& b);

// Absolute path derived from the current directory, without normalizing
// case or resolving links. Returns the input when it cannot be resolved.
std::wstring FullPathOf(const std::wstring& p);

// Robust "same file" test: compares normalized full paths and, when both
// files exist, their volume serial number and file index (handles hard links,
// symlinks and differently-spelled paths).
bool PathsEquivalent(const std::wstring& a, const std::wstring& b);

// A suffix is appended to a file name stem, so it must not contain path
// separators or characters that are invalid in Windows file names.
bool IsValidNameSuffix(const std::wstring& s);

// Inserts "-n" before the extension ("a.avif" -> "a-1.avif").
std::wstring InsertCounter(const std::wstring& base, int n);

bool FileExists(const std::wstring& p);

// Splits "a, b; c" into {"a", "b", "c"} (comma, semicolon or whitespace).
std::vector<std::wstring> SplitSuffixList(const std::wstring& value);

// Longest suffixes first so that nested/overlapping suffixes strip cleanly.
void NormalizeSuffixes(std::vector<std::wstring>* list);

// Appends `s` unless an equal suffix (case-insensitive) is already present.
void AddSuffixUnique(std::vector<std::wstring>* list, const std::wstring& s);

struct NameInfo {
  bool is_temp = false;
  std::wstring base_stem;
};

// Strips configured intermediate suffixes (for example "_DxO" or
// "_openWith"), even when nested, and a trailing original raw/export
// extension exposed in the stem (for example "IMG_0001.ARW_DxO").
NameInfo AnalyzeName(const std::wstring& stem,
                     const std::vector<std::wstring>& temp_suffixes);

// Builds the preferred output path. `extension` includes the leading dot.
// When the result would collide with the input file, `fallback_suffix` is
// appended before the extension so the input is never overwritten by default.
std::wstring ChooseOutputPath(const std::wstring& input,
                              const std::wstring& outdir,
                              const std::wstring& suffix,
                              const std::wstring& extension,
                              const std::wstring& fallback_suffix,
                              const std::vector<std::wstring>& temp_suffixes);

}  // namespace pl
