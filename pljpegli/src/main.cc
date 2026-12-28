// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// pljpegli: DxO PhotoLab friendly jpegli front-end.
//
// PhotoLab's "Export to application" renders the selected images (typically
// 16-bit TIFF or PNG) and launches this executable with the temporary file
// paths. pljpegli decodes them through Windows Imaging Component (TIFF, PNG,
// JPEG, ...), keeps the embedded ICC profile and EXIF/XMP metadata, and
// encodes the result with Google's jpegli.

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <exception>
#include <filesystem>
#include <new>
#include <string>
#include <vector>

#include "common.h"
#include "encode.h"
#include "progress_window.h"
#include "win_decode.h"

// Declared here instead of including lib/jpegli/encode.h: jmorecfg.h defines
// `boolean`, which clashes with rpcndr.h pulled in by <windows.h>.
extern "C" float jpegli_quality_to_distance(int quality);

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

#ifndef PLJPEGLI_VERSION
#define PLJPEGLI_VERSION "1.0.0"
#endif
#ifndef JPEGLI_GIT_REV
#define JPEGLI_GIT_REV "unknown"
#endif
#define PL_WIDEN_IMPL(x) L##x
#define PL_WIDEN(x) PL_WIDEN_IMPL(x)

namespace {

const wchar_t* kToolName = L"pljpegli";
const wchar_t* kVersionW = PL_WIDEN(PLJPEGLI_VERSION);
constexpr size_t kMaxLogSize = 2 * 1024 * 1024;

struct Config {
  pl::EncodeOptions enc;
  std::wstring outdir;  // empty = next to input
  std::wstring suffix = L"_jpegli";
  // Suffixes that identify PhotoLab intermediate files (matched
  // case-insensitively at the end of the file stem, before the extension).
  // Configurable via `temp_suffixes` in pljpegli.ini for compatibility with
  // other PhotoLab versions.
  std::vector<std::wstring> temp_suffixes = {L"_openWith", L"_DxO"};
  bool overwrite = true;
  bool delete_temp = true;
  bool log = true;
  bool gui_errors = true;
  bool progress = true;
  bool quiet = false;
  bool verbose = false;
};

// ---------------------------------------------------------------------------
// Console / log output
// ---------------------------------------------------------------------------

bool IsUsableHandle(HANDLE h) {
  return h != nullptr && h != INVALID_HANDLE_VALUE &&
         GetFileType(h) != FILE_TYPE_UNKNOWN;
}

bool IsRedirectedHandle(HANDLE h) {
  if (!h) return false;
  const DWORD type = GetFileType(h);
  return type == FILE_TYPE_PIPE || type == FILE_TYPE_DISK;
}

void WriteHandle(HANDLE h, const std::wstring& s) {
  if (!h || s.empty()) return;
  DWORD mode = 0;
  if (GetConsoleMode(h, &mode)) {
    size_t off = 0;
    while (off < s.size()) {
      DWORD chunk = (DWORD)std::min<size_t>(s.size() - off, 16384);
      DWORD written = 0;
      if (!WriteConsoleW(h, s.data() + off, chunk, &written, nullptr) ||
          written == 0)
        break;
      off += written;
    }
  } else {
    std::string u = pl::WideToUtf8(s);
    size_t off = 0;
    while (off < u.size()) {
      DWORD chunk = (DWORD)std::min<size_t>(u.size() - off, 1u << 24);
      DWORD written = 0;
      if (!WriteFile(h, u.data() + off, chunk, &written, nullptr) ||
          written == 0)
        break;
      off += written;
    }
  }
}

std::wstring Timestamp() {
  SYSTEMTIME st;
  GetLocalTime(&st);
  wchar_t buf[32];
  swprintf(buf, 32, L"%04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth,
           st.wDay, st.wHour, st.wMinute, st.wSecond);
  return buf;
}

class Output {
 public:
  ~Output() { Close(); }

  void Init(bool want_log) {
    h_out_ = GetStdHandle(STD_OUTPUT_HANDLE);
    h_err_ = GetStdHandle(STD_ERROR_HANDLE);
    if (!IsUsableHandle(h_out_)) h_out_ = nullptr;
    if (!IsUsableHandle(h_err_)) h_err_ = nullptr;
    // Attach to the parent console whenever possible (also when stdout is
    // redirected) so we can tell a terminal launch from a GUI launch such as
    // DxO PhotoLab. If no console exists, a progress window is used instead.
    if (GetConsoleWindow() == nullptr) AttachConsole(ATTACH_PARENT_PROCESS);
    if (!h_out_ && !h_err_ && GetConsoleWindow() != nullptr) {
      h_out_ = CreateFileW(L"CONOUT$", GENERIC_WRITE,
                           FILE_SHARE_WRITE | FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, 0, nullptr);
      if (h_out_ == INVALID_HANDLE_VALUE) h_out_ = nullptr;
      h_err_ = h_out_;
    }
    has_console_ = (h_out_ != nullptr || h_err_ != nullptr);
    has_redirected_stdio_ =
        IsRedirectedHandle(h_out_) || IsRedirectedHandle(h_err_);
    DWORD out_mode = 0;
    DWORD err_mode = 0;
    h_out_is_console_ =
        h_out_ != nullptr && GetConsoleMode(h_out_, &out_mode) != 0;
    const bool err_is_console =
        h_err_ != nullptr && GetConsoleMode(h_err_, &err_mode) != 0;
    is_console_attached_ = (GetConsoleWindow() != nullptr) ||
                           h_out_is_console_ || err_is_console;
    if (want_log) OpenLog();
  }

  bool has_console() const { return has_console_; }
  bool is_console_attached() const { return is_console_attached_; }
  bool has_redirected_stdio() const { return has_redirected_stdio_; }

  // Simple file-level progress bar for 2 or more inputs on a real console.
  // Nothing is written to the log file and nothing is shown when stdout is
  // redirected or the process has no console (a progress window is used then).
  void BeginProgress(int total) {
    if (!h_out_is_console_ || total < 2) return;
    progress_total_ = total;
    DrawProgress(0);
  }
  void UpdateProgress(int done) {
    if (!h_out_is_console_ || progress_total_ < 2) return;
    DrawProgress(done);
  }
  void EndProgress() {
    if (progress_total_ <= 0) return;
    EraseProgress();
    progress_total_ = 0;
  }

  void Info(const std::wstring& msg) {
    EraseProgress();
    if (h_out_) WriteHandle(h_out_, msg + L"\r\n");
    WriteLog(L"INFO  " + msg);
  }
  void Error(const std::wstring& msg) {
    EraseProgress();
    if (h_err_) WriteHandle(h_err_, L"error: " + msg + L"\r\n");
    WriteLog(L"ERROR " + msg);
  }
  void Raw(const std::wstring& msg) {
    EraseProgress();
    if (h_out_) WriteHandle(h_out_, msg);
  }

  void Close() {
    EraseProgress();
    if (log_) {
      fclose(log_);
      log_ = nullptr;
    }
  }

 private:
  void EraseProgress() {
    if (!progress_visible_ || !h_out_) return;
    std::wstring blank(progress_last_len_, L' ');
    WriteHandle(h_out_, L"\r" + blank + L"\r");
    progress_visible_ = false;
    progress_last_len_ = 0;
  }

  void DrawProgress(int done) {
    if (!h_out_is_console_ || progress_total_ < 2) return;
    if (done < 0) done = 0;
    if (done > progress_total_) done = progress_total_;
    int digits = 1;
    for (int t = progress_total_; t >= 10; t /= 10) ++digits;
    int width = 80;
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (GetConsoleScreenBufferInfo(h_out_, &csbi)) {
      int w = (int)(csbi.srWindow.Right - csbi.srWindow.Left) + 1;
      if (w > 0) width = w;
    }
    // Fixed characters: brackets, spaces, percent, parentheses and slashes.
    int bar = width - (11 + digits * 2);
    if (bar > 20) bar = 20;
    if (bar < 4) {
      EraseProgress();
      return;
    }
    int filled = (int)(((long long)done * bar) / progress_total_);
    if (filled > bar) filled = bar;
    int percent =
        (int)(((long long)done * 100 + progress_total_ / 2) / progress_total_);
    wchar_t tail[64];
    swprintf(tail, 64, L" %3d%% (%*d/%d)", percent, digits, done, progress_total_);
    std::wstring line;
    line.reserve((size_t)bar + 40);
    line += L'[';
    line.append((size_t)filled, L'#');
    line.append((size_t)(bar - filled), L'-');
    line += L']';
    line += tail;
    std::wstring out = L"\r" + line;
    if (progress_last_len_ > line.size()) {
      out.append(progress_last_len_ - line.size(), L' ');
    }
    out += L'\r';
    WriteHandle(h_out_, out);
    progress_visible_ = true;
    if (line.size() > progress_last_len_) progress_last_len_ = line.size();
  }

  void OpenLog() {
    try {
      wchar_t local[MAX_PATH];
      DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
      std::error_code ec;
      fs::path dir;
      if (n > 0 && n < MAX_PATH) {
        dir = fs::path(local) / L"pljpegli";
      } else {
        fs::path tmp = fs::temp_directory_path(ec);
        if (ec || tmp.empty()) return;
        dir = tmp / L"pljpegli";
      }
      fs::create_directories(dir, ec);
      if (ec) return;
      fs::path file = dir / L"pljpegli.log";
      if (fs::exists(file, ec) && fs::file_size(file, ec) > kMaxLogSize) {
        fs::path old = dir / L"pljpegli.log.old";
        fs::remove(old, ec);
        fs::rename(file, old, ec);
      }
      if (_wfopen_s(&log_, file.c_str(), L"ab") != 0) log_ = nullptr;
    } catch (...) {
      log_ = nullptr;
    }
  }

  void WriteLog(const std::wstring& line) {
    if (!log_) return;
    std::string u = pl::WideToUtf8(Timestamp() + L" " + line + L"\r\n");
    fwrite(u.data(), 1, u.size(), log_);
    fflush(log_);
  }

  HANDLE h_out_ = nullptr;
  HANDLE h_err_ = nullptr;
  bool has_console_ = false;
  bool is_console_attached_ = false;
  bool has_redirected_stdio_ = false;
  bool h_out_is_console_ = false;
  int progress_total_ = 0;
  bool progress_visible_ = false;
  size_t progress_last_len_ = 0;
  FILE* log_ = nullptr;
};

// ---------------------------------------------------------------------------
// Path helpers
// ---------------------------------------------------------------------------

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

// Robust "same file" test: compares normalized full paths and, when both
// files exist, their volume serial number and file index (handles hard links,
// symlinks and differently-spelled paths such as "photo.jpg" vs
// "C:\dir\.\photo.jpg").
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

// A suffix is appended to a file name stem, so it must not contain path
// separators or characters that are invalid in Windows file names.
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
  // base ends with ".jpg"
  if (base.size() <= 4) return base + L"-" + std::to_wstring(n);
  return base.substr(0, base.size() - 4) + L"-" + std::to_wstring(n) + L".jpg";
}

bool FileExists(const std::wstring& p) {
  DWORD attr = GetFileAttributesW(p.c_str());
  return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

// ---------------------------------------------------------------------------
// Help / version
// ---------------------------------------------------------------------------

void PrintHelp(Output* out) {
  out->Raw(
      std::wstring(L"pljpegli ") + kVersionW +
      L" - encode images with jpegli (DxO PhotoLab friendly)\r\n"
      L"\r\n"
      L"Usage: pljpegli.exe [OPTIONS] INPUT [INPUT...]\r\n"
      L"\r\n"
      L"INPUT may be TIFF (8/16-bit), PNG (8/16-bit), JPEG, BMP or GIF.\r\n"
      L"PhotoLab's intermediate files (suffixes configured via 'temp_suffixes' in\r\n"
      L"pljpegli.ini; default: '*_DxO.*' and '*_openWith.*') are detected\r\n"
      L"automatically: the suffix is stripped for the output name and the\r\n"
      L"intermediate file is deleted after a successful encode (configurable\r\n"
      L"with delete_temp / --keep-temp).\r\n"
      L"\r\n"
      L"Encoding options (override pljpegli.ini next to the exe):\r\n"
      L"  -q, --quality N        Quality 1..100 (remapped to distance; default: distance 1.0)\r\n"
      L"  -d, --distance D       Butteraugli distance 0..25, lower = better (default 1.0)\r\n"
      L"      --chroma C         Chroma subsampling: 444 (default), 440, 422, 420\r\n"
      L"  -p, --progressive N    Progressive level 0..2 (default 2)\r\n"
      L"      --no-adaptive-quantization\r\n"
      L"      --no-exif          Do not copy EXIF metadata\r\n"
      L"      --no-icc           Do not embed the ICC profile\r\n"
      L"      --no-xmp           Do not copy XMP metadata\r\n"
      L"\r\n"
      L"Output options:\r\n"
      L"  -o, --out DIR          Output directory (default: same folder as INPUT)\r\n"
      L"      --suffix STR       Suffix added to the base name (default: _jpegli)\r\n"
      L"      --overwrite        Overwrite existing output files (default)\r\n"
      L"      --no-overwrite     Choose a unique name instead of overwriting\r\n"
      L"      --delete-temp      Delete intermediate inputs (temp_suffixes) after success (default)\r\n"
      L"      --keep-temp        Keep the PhotoLab intermediate input files\r\n"
      L"      --temp-suffix STR  Also treat files ending in STR as intermediate (repeatable)\r\n"
      L"\r\n"
      L"Other options:\r\n"
      L"      --config PATH      Use a specific ini file instead of pljpegli.ini\r\n"
      L"      --quiet            Suppress per-file progress output\r\n"
      L"      --verbose          Print extra details\r\n"
      L"      --no-gui           Never show a message box on errors\r\n"
      L"      --no-progress      Do not show progress output or the progress window\r\n"
      L"  -h, --help             Show this help\r\n"
      L"      --version          Show version information\r\n"
      L"\r\n"
      L"Examples:\r\n"
      L"  pljpegli.exe NZ6_1222_DxO.tif                -> NZ6_1222_jpegli.jpg\r\n"
      L"  pljpegli.exe IMG_0001_openWith.tif           -> IMG_0001_jpegli.jpg\r\n"
      L"  pljpegli.exe -q 92 --chroma 420 photo.tif     -> photo_jpegli.jpg\r\n"
      L"  pljpegli.exe -o D:\\Export *.tif               -> D:\\Export\\<name>_jpegli.jpg\r\n");
}

void PrintVersion(Output* out) {
  out->Raw(std::wstring(L"pljpegli ") + kVersionW + L" (jpegli git " +
           pl::Utf8ToWide(JPEGLI_GIT_REV) +
           L", Windows x64, WIC + libjpegli)\r\n");
}

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------

bool ParseIntRange(const std::wstring& s, int lo, int hi, int* out) {
  wchar_t* end = nullptr;
  long v = wcstol(s.c_str(), &end, 10);
  if (end == s.c_str() || *end != 0 || v < lo || v > hi) return false;
  *out = (int)v;
  return true;
}

bool ParseFloatRange(const std::wstring& s, double lo, double hi, float* out) {
  wchar_t* end = nullptr;
  double v = wcstod(s.c_str(), &end);
  if (end == s.c_str() || *end != 0 || !(v >= lo && v <= hi)) return false;
  *out = (float)v;
  return true;
}

// Splits "a, b; c" into {"a", "b", "c"} (comma, semicolon or whitespace).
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

// Longest suffixes first so that nested/overlapping suffixes strip cleanly.
void NormalizeSuffixes(std::vector<std::wstring>* list) {
  std::stable_sort(list->begin(), list->end(),
                   [](const std::wstring& a, const std::wstring& b) {
                     return a.size() > b.size();
                   });
}

void AddSuffixUnique(std::vector<std::wstring>* list, const std::wstring& s) {
  std::wstring lower = pl::ToLower(s);
  for (const auto& e : *list) {
    if (pl::ToLower(e) == lower) return;
  }
  list->push_back(s);
}

std::wstring ReadTextFile(const std::wstring& path, bool* ok) {
  *ok = false;
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return L"";
  LARGE_INTEGER size;
  if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 || size.QuadPart > (8 << 20)) {
    CloseHandle(h);
    return L"";
  }
  std::string bytes((size_t)size.QuadPart, '\0');
  size_t done = 0;
  while (done < bytes.size()) {
    DWORD chunk = (DWORD)std::min<size_t>(bytes.size() - done, 1u << 24);
    DWORD read = 0;
    if (!ReadFile(h, bytes.data() + done, chunk, &read, nullptr)) {
      CloseHandle(h);
      return L"";
    }
    done += read;
    if (read == 0) break;
  }
  CloseHandle(h);
  if (done != bytes.size()) return L"";
  bytes.resize(done);
  *ok = true;
  if (bytes.size() >= 2 && (uint8_t)bytes[0] == 0xFF && (uint8_t)bytes[1] == 0xFE) {
    std::wstring w((bytes.size() - 2) / 2, L'\0');
    memcpy(w.data(), bytes.data() + 2, w.size() * 2);
    return w;
  }
  if (bytes.size() >= 3 && (uint8_t)bytes[0] == 0xEF &&
      (uint8_t)bytes[1] == 0xBB && (uint8_t)bytes[2] == 0xBF) {
    bytes.erase(0, 3);
  }
  return pl::Utf8ToWide(bytes);
}

bool LoadIni(const std::wstring& path, Config* cfg,
             std::vector<std::wstring>* warnings) {
  bool ok = false;
  std::wstring text = ReadTextFile(path, &ok);
  if (!ok) return false;
  bool has_quality = false;
  bool has_distance = false;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t eol = text.find_first_of(L"\r\n", pos);
    std::wstring line =
        text.substr(pos, eol == std::wstring::npos ? std::wstring::npos : eol - pos);
    if (eol == std::wstring::npos) {
      pos = text.size() + 1;
    } else {
      wchar_t eol_ch = text[eol];
      pos = eol + 1;
      if (eol_ch == L'\r' && pos < text.size() && text[pos] == L'\n') ++pos;
    }
    line = pl::Trim(line);
    if (line.empty() || line[0] == L'#' || line[0] == L';') continue;
    size_t eq = line.find(L'=');
    if (eq == std::wstring::npos) {
      warnings->push_back(L"ignoring malformed config line: " + line);
      continue;
    }
    std::wstring key = pl::ToLower(pl::Trim(line.substr(0, eq)));
    std::wstring value = pl::Trim(line.substr(eq + 1));
    bool b = false;
    int iv = 0;
    float fv = 0;
    if (key == L"quality") {
      if (ParseIntRange(value, 1, 100, &iv)) {
        cfg->enc.quality = iv;
        has_quality = true;
      } else {
        warnings->push_back(L"invalid quality value: " + value);
      }
    } else if (key == L"distance") {
      if (ParseFloatRange(value, 0.0, 25.0, &fv)) {
        cfg->enc.distance = fv;
        has_distance = true;
      } else {
        warnings->push_back(L"invalid distance value: " + value);
      }
    } else if (key == L"chroma" || key == L"chroma_subsampling") {
      if (value == L"444" || value == L"440" || value == L"422" || value == L"420") {
        cfg->enc.chroma = pl::WideToUtf8(value);
      } else {
        warnings->push_back(L"invalid chroma value: " + value);
      }
    } else if (key == L"progressive" || key == L"progressive_level") {
      if (ParseIntRange(value, 0, 2, &iv)) {
        cfg->enc.progressive = iv;
      } else {
        warnings->push_back(L"invalid progressive value: " + value);
      }
    } else if (key == L"adaptive_quantization") {
      if (pl::ParseBool(value, &b)) cfg->enc.adaptive_quant = b;
      else warnings->push_back(L"invalid boolean value for adaptive_quantization: " + value);
    } else if (key == L"keep_exif") {
      if (pl::ParseBool(value, &b)) cfg->enc.keep_exif = b;
      else warnings->push_back(L"invalid boolean value for keep_exif: " + value);
    } else if (key == L"keep_icc") {
      if (pl::ParseBool(value, &b)) cfg->enc.keep_icc = b;
      else warnings->push_back(L"invalid boolean value for keep_icc: " + value);
    } else if (key == L"keep_xmp") {
      if (pl::ParseBool(value, &b)) cfg->enc.keep_xmp = b;
      else warnings->push_back(L"invalid boolean value for keep_xmp: " + value);
    } else if (key == L"overwrite") {
      if (pl::ParseBool(value, &b)) cfg->overwrite = b;
      else warnings->push_back(L"invalid boolean value for overwrite: " + value);
    } else if (key == L"delete_temp") {
      if (pl::ParseBool(value, &b)) cfg->delete_temp = b;
      else warnings->push_back(L"invalid boolean value for delete_temp: " + value);
    } else if (key == L"log") {
      if (pl::ParseBool(value, &b)) cfg->log = b;
      else warnings->push_back(L"invalid boolean value for log: " + value);
    } else if (key == L"gui_errors") {
      if (pl::ParseBool(value, &b)) cfg->gui_errors = b;
      else warnings->push_back(L"invalid boolean value for gui_errors: " + value);
    } else if (key == L"progress") {
      if (pl::ParseBool(value, &b)) cfg->progress = b;
      else warnings->push_back(L"invalid boolean value for progress: " + value);
    } else if (key == L"suffix") {
      if (IsValidNameSuffix(value)) {
        cfg->suffix = value;
      } else {
        warnings->push_back(
            L"invalid suffix value (path separators or invalid filename "
            L"characters are not allowed): " + value);
      }
    } else if (key == L"temp_suffixes" || key == L"intermediate_suffixes") {
      std::vector<std::wstring> parsed = SplitSuffixList(value);
      if (parsed.empty()) {
        warnings->push_back(
            L"temp_suffixes is empty; keeping the defaults (_openWith, _DxO)");
      } else {
        cfg->temp_suffixes = std::move(parsed);
        NormalizeSuffixes(&cfg->temp_suffixes);
      }
    } else if (key == L"outdir" || key == L"output_dir") {
      if (value.empty()) {
        cfg->outdir.clear();
      } else {
        fs::path p(ExpandEnv(value));
        if (p.is_relative()) p = fs::path(ExeDir()) / p;
        cfg->outdir = p.lexically_normal().wstring();
      }
    } else {
      warnings->push_back(L"unknown config key: " + key);
    }
  }
  // `quality` takes precedence over `distance` when both appear in the ini.
  cfg->enc.use_quality = has_quality;
  (void)has_distance;
  return true;
}

// ---------------------------------------------------------------------------
// Processing
// ---------------------------------------------------------------------------

struct NameInfo {
  bool is_temp = false;
  std::wstring base_stem;
};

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
      if (sl > 0 && s.size() > sl && pl::EndsWithNoCase(s, suf)) {
        info.is_temp = true;
        s.resize(s.size() - sl);
        changed = true;
        for (const wchar_t* ext : kExts) {
          size_t el = wcslen(ext);
          if (s.size() > el && pl::EndsWithNoCase(s, ext)) {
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

std::wstring ChooseOutputPath(const std::wstring& input, const Config& cfg) {
  fs::path in(input);
  fs::path dir = cfg.outdir.empty() ? in.parent_path() : fs::path(cfg.outdir);
  NameInfo ni = AnalyzeName(in.stem().wstring(), cfg.temp_suffixes);
  std::wstring stem = ni.base_stem + cfg.suffix;
  if (stem.empty()) stem = in.stem().wstring() + L"_jpegli";
  std::wstring candidate = (dir / (stem + L".jpg")).wstring();
  // Never pick the input file itself (covers relative paths, "."/".." and
  // symlinks/hard links pointing at the input).
  if (PathsEquivalent(candidate, input)) {
    candidate = (dir / (stem + L"_jpegli.jpg")).wstring();
  }
  return candidate;
}

enum class WriteResult { kOk, kExists, kBusy, kError };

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

WriteResult WriteFileAtomic(const std::wstring& path,
                            const std::vector<uint8_t>& data, bool overwrite,
                            std::wstring* err) {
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

std::wstring DescribeQuality(const Config& cfg) {
  wchar_t buf[128];
  if (cfg.enc.use_quality) {
    swprintf(buf, 128, L"quality %d (distance %.3f)", cfg.enc.quality,
             (double)jpegli_quality_to_distance(cfg.enc.quality));
  } else {
    swprintf(buf, 128, L"distance %.3f", (double)cfg.enc.distance);
  }
  return buf;
}

bool ProcessFile(IWICImagingFactory* factory, const std::wstring& input,
                 const Config& cfg, Output* out, std::wstring* error) {
  auto t0 = std::chrono::steady_clock::now();
  if (!FileExists(input)) {
    *error = L"file not found";
    return false;
  }
  std::error_code ec;
  uint64_t input_size = fs::file_size(input, ec);
  if (ec) input_size = 0;

  pl::DecodedImage img;
  std::wstring derr;
  std::vector<std::string> meta_warnings;
  if (!pl::DecodeImageWithWic(factory, input, &img, &derr, &meta_warnings)) {
    *error = L"cannot decode image: " + derr;
    return false;
  }
  fs::path in_path(input);
  NameInfo ni = AnalyzeName(in_path.stem().wstring(), cfg.temp_suffixes);
  const std::wstring base = ChooseOutputPath(input, cfg);
  std::wstring output = base;

  std::vector<uint8_t> jpeg;
  std::string eerr;
  if (!pl::EncodeJpegli(img, cfg.enc, &jpeg, &eerr, &meta_warnings)) {
    *error = L"jpegli encoding failed: " + pl::Utf8ToWide(eerr);
    return false;
  }
  for (const auto& w : meta_warnings) {
    out->Info(L"note: " + in_path.filename().wstring() + L": " +
              pl::Utf8ToWide(w));
  }

  std::wstring werr;
  WriteResult wr = WriteResult::kError;
  if (cfg.overwrite) {
    wr = WriteFileAtomic(base, jpeg, true, &werr);
    if (wr == WriteResult::kBusy) {
      // The existing output file is in use or read-only and cannot be
      // replaced. Keep the export working by choosing the next -1, -2, ...
      // name instead of failing.
      for (int n = 1; n < 10000; ++n) {
        output = InsertCounter(base, n);
        if (PathsEquivalent(input, output)) continue;
        wr = WriteFileAtomic(output, jpeg, false, &werr);
        if (wr != WriteResult::kExists) break;
      }
      if (wr == WriteResult::kExists) {
        *error = L"cannot find a unique output file name for " + base;
        return false;
      }
      if (wr == WriteResult::kOk) {
        out->Info(L"note: " + fs::path(base).filename().wstring() +
                  L" could not be replaced (in use or read-only); saved as " +
                  fs::path(output).filename().wstring());
      }
    }
  } else {
    // No-overwrite: move without replacing and retry -1, -2, ... on collision.
    for (int n = 0; n < 10000; ++n) {
      output = (n == 0) ? base : InsertCounter(base, n);
      if (PathsEquivalent(input, output)) continue;
      wr = WriteFileAtomic(output, jpeg, false, &werr);
      if (wr != WriteResult::kExists) break;
    }
    if (wr == WriteResult::kExists) {
      *error = L"cannot find a unique output file name for " + base;
      return false;
    }
  }
  if (wr != WriteResult::kOk) {
    *error = L"cannot write " + output + L": " + werr;
    return false;
  }
  bool temp_deleted = false;
  std::wstring cleanup_note;
  if (ni.is_temp && cfg.delete_temp && !PathsEquivalent(input, output)) {
    if (DeleteFileW(input.c_str())) {
      temp_deleted = true;
    } else {
      cleanup_note = L" (could not remove intermediate file: error " +
                     std::to_wstring(GetLastError()) + L")";
    }
  }
  auto t1 = std::chrono::steady_clock::now();
  double secs = std::chrono::duration<double>(t1 - t0).count();
  double num_pixels = (double)img.width * (double)img.height;
  double bpp = num_pixels > 0 ? (double)jpeg.size() * 8.0 / num_pixels : 0.0;

  if (!cfg.quiet) {
    std::wstring msg = in_path.filename().wstring() + L" -> " +
                       fs::path(output).filename().wstring() + L" | " +
                       std::to_wstring(img.width) + L"x" +
                       std::to_wstring(img.height) + L" " + img.format + L" | " +
                       DescribeQuality(cfg) + L" | " + HumanSize(input_size) +
                       L" -> " + HumanSize(jpeg.size()) + L" (";
    wchar_t tail[128];
    swprintf(tail, 128, L"%.3f bpp) | chroma %hs", bpp, cfg.enc.chroma.c_str());
    msg += tail;
    msg += L" | ICC ";
    msg += (cfg.enc.keep_icc && !img.icc.empty()) ? L"yes" : L"no";
    msg += L" | EXIF ";
    msg += (cfg.enc.keep_exif && !img.exif.empty()) ? L"yes" : L"no";
    msg += L" | XMP ";
    msg += (cfg.enc.keep_xmp && !img.xmp.empty() &&
            img.xmp.size() <= pl::kMaxJpegXmpBytes)
               ? L"yes"
               : L"no";
    swprintf(tail, 128, L" | %.2fs", secs);
    msg += tail;
    if (temp_deleted) msg += L" | temp removed";
    msg += cleanup_note;
    out->Info(msg);
  }
  return true;
}

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------

struct CliOverrides {
  bool has_quality = false;
  int quality = 90;
  bool has_distance = false;
  float distance = 1.0f;
  bool quality_last = false;  // true if -q appeared after -d
  bool has_chroma = false;
  std::wstring chroma;
  bool has_progressive = false;
  int progressive = 2;
  bool no_adaptive = false;
  bool no_exif = false;
  bool no_icc = false;
  bool no_xmp = false;
  bool has_outdir = false;
  std::wstring outdir;
  bool has_suffix = false;
  std::wstring suffix;
  std::vector<std::wstring> extra_temp_suffixes;
  bool has_overwrite = false;
  bool overwrite = true;
  bool has_delete_temp = false;
  bool delete_temp = true;
  bool quiet = false;
  bool verbose = false;
  bool no_gui = false;
  bool no_progress = false;
};

int Run(int argc, wchar_t** argv) {
  std::vector<std::wstring> inputs;
  std::vector<std::wstring> arg_errors;
  std::vector<std::wstring> warnings;
  CliOverrides ov;
  bool help = false, version = false;
  bool end_of_options = false;
  std::wstring config_override;

  auto need_value = [&](int* i, const std::wstring& opt, std::wstring* value) -> bool {
    if (*i + 1 >= argc) {
      arg_errors.push_back(L"missing value for " + opt);
      return false;
    }
    *value = argv[++(*i)];
    return true;
  };

  for (int i = 1; i < argc; ++i) {
    std::wstring a = argv[i];
    if (end_of_options || a.empty() || a[0] != L'-' || a == L"-") {
      inputs.push_back(a);
      continue;
    }
    if (a == L"--") {
      end_of_options = true;
      continue;
    }
    if (a == L"-h" || a == L"--help") {
      help = true;
      continue;
    }
    if (a == L"--version") {
      version = true;
      continue;
    }
    std::wstring value;
    if (a == L"-q" || a == L"--quality") {
      if (need_value(&i, a, &value)) {
        int q = 0;
        if (ParseIntRange(value, 1, 100, &q)) {
          ov.has_quality = true;
          ov.quality = q;
          ov.quality_last = true;
        } else {
          arg_errors.push_back(L"invalid quality: " + value);
        }
      }
    } else if (a == L"-d" || a == L"--distance") {
      if (need_value(&i, a, &value)) {
        float d = 0;
        if (ParseFloatRange(value, 0.0, 25.0, &d)) {
          ov.has_distance = true;
          ov.distance = d;
          ov.quality_last = false;
        } else {
          arg_errors.push_back(L"invalid distance: " + value);
        }
      }
    } else if (a == L"--chroma" || a == L"--chroma_subsampling") {
      if (need_value(&i, a, &value)) {
        if (value == L"444" || value == L"440" || value == L"422" || value == L"420") {
          ov.has_chroma = true;
          ov.chroma = value;
        } else {
          arg_errors.push_back(L"invalid chroma: " + value);
        }
      }
    } else if (a == L"-p" || a == L"--progressive") {
      if (need_value(&i, a, &value)) {
        int p = 0;
        if (ParseIntRange(value, 0, 2, &p)) {
          ov.has_progressive = true;
          ov.progressive = p;
        } else {
          arg_errors.push_back(L"invalid progressive level: " + value);
        }
      }
    } else if (a == L"--no-adaptive-quantization") {
      ov.no_adaptive = true;
    } else if (a == L"--no-exif") {
      ov.no_exif = true;
    } else if (a == L"--no-icc") {
      ov.no_icc = true;
    } else if (a == L"--no-xmp") {
      ov.no_xmp = true;
    } else if (a == L"-o" || a == L"--out") {
      if (need_value(&i, a, &value)) {
        std::wstring expanded = ExpandEnv(value);
        if (expanded.empty()) {
          arg_errors.push_back(L"empty output directory");
        } else {
          std::error_code ec;
          fs::path abs = fs::absolute(fs::path(expanded), ec);
          ov.has_outdir = true;
          ov.outdir = (ec ? fs::path(expanded) : abs).lexically_normal().wstring();
        }
      }
    } else if (a == L"--suffix") {
      if (need_value(&i, a, &value)) {
        if (!IsValidNameSuffix(value)) {
          arg_errors.push_back(
              L"invalid suffix (path separators or invalid filename "
              L"characters are not allowed): " + value);
        } else {
          ov.has_suffix = true;
          ov.suffix = value;
        }
      }
    } else if (a == L"--temp-suffix") {
      if (need_value(&i, a, &value)) {
        if (value.empty()) {
          arg_errors.push_back(L"empty value for --temp-suffix");
        } else {
          ov.extra_temp_suffixes.push_back(value);
        }
      }
    } else if (a == L"--overwrite") {
      ov.has_overwrite = true;
      ov.overwrite = true;
    } else if (a == L"--no-overwrite") {
      ov.has_overwrite = true;
      ov.overwrite = false;
    } else if (a == L"--delete-temp") {
      ov.has_delete_temp = true;
      ov.delete_temp = true;
    } else if (a == L"--keep-temp") {
      ov.has_delete_temp = true;
      ov.delete_temp = false;
    } else if (a == L"--config") {
      if (need_value(&i, a, &value)) config_override = value;
    } else if (a == L"--quiet") {
      ov.quiet = true;
    } else if (a == L"--verbose") {
      ov.verbose = true;
    } else if (a == L"--no-gui") {
      ov.no_gui = true;
    } else if (a == L"--no-progress") {
      ov.no_progress = true;
    } else {
      arg_errors.push_back(L"unknown option: " + a);
    }
  }

  Config cfg;
  std::wstring ini_path = config_override.empty()
                              ? (fs::path(ExeDir()) / L"pljpegli.ini").wstring()
                              : config_override;
  bool ini_loaded = LoadIni(ini_path, &cfg, &warnings);
  if (!ini_loaded && !config_override.empty()) {
    arg_errors.push_back(L"cannot read config file: " + ini_path);
  }

  // Apply CLI overrides on top of the ini / defaults.
  if (ov.has_quality || ov.has_distance) {
    if (ov.quality_last) {
      cfg.enc.use_quality = true;
      cfg.enc.quality = ov.quality;
    } else {
      cfg.enc.use_quality = false;
      cfg.enc.distance = ov.distance;
    }
  }
  if (ov.has_chroma) cfg.enc.chroma = pl::WideToUtf8(ov.chroma);
  if (ov.has_progressive) cfg.enc.progressive = ov.progressive;
  if (ov.no_adaptive) cfg.enc.adaptive_quant = false;
  if (ov.no_exif) cfg.enc.keep_exif = false;
  if (ov.no_icc) cfg.enc.keep_icc = false;
  if (ov.no_xmp) cfg.enc.keep_xmp = false;
  if (ov.has_outdir) cfg.outdir = ov.outdir;
  if (ov.has_suffix) cfg.suffix = ov.suffix;
  for (const auto& s : ov.extra_temp_suffixes) {
    AddSuffixUnique(&cfg.temp_suffixes, s);
  }
  NormalizeSuffixes(&cfg.temp_suffixes);
  if (ov.has_overwrite) cfg.overwrite = ov.overwrite;
  if (ov.has_delete_temp) cfg.delete_temp = ov.delete_temp;
  if (ov.quiet) cfg.quiet = true;
  if (ov.verbose) cfg.verbose = true;
  if (ov.no_gui) cfg.gui_errors = false;
  if (ov.no_progress) cfg.progress = false;

  Output out;
  out.Init(cfg.log);

  if (help) {
    PrintHelp(&out);
    out.Close();
    return 0;
  }
  if (version) {
    PrintVersion(&out);
    out.Close();
    return 0;
  }
  for (const auto& w : warnings) out.Info(L"config: " + w);

  if (!arg_errors.empty()) {
    for (const auto& e : arg_errors) out.Error(e);
    out.Raw(L"Use 'pljpegli.exe --help' for usage.\r\n");
    if (!out.has_console() && cfg.gui_errors) {
      std::wstring msg = arg_errors.front() +
                         L"\n\nUse 'pljpegli.exe --help' for usage.";
      MessageBoxW(nullptr, msg.c_str(), kToolName,
                  MB_ICONERROR | MB_OK | MB_SETFOREGROUND);
    }
    out.Close();
    return 2;
  }
  if (inputs.empty()) {
    out.Raw(L"pljpegli: no input files.\r\n");
    PrintHelp(&out);
    if (!out.has_console() && cfg.gui_errors) {
      MessageBoxW(nullptr,
                  L"No input files were given.\n\nAdd this executable in DxO PhotoLab via "
                  L"Image > Export to > Application, or run it from a terminal with "
                  L"image files as arguments.",
                  kToolName, MB_ICONINFORMATION | MB_OK | MB_SETFOREGROUND);
    }
    out.Close();
    return 2;
  }

  HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (FAILED(hr)) {
    out.Error(L"COM initialization failed");
    out.Close();
    return 1;
  }
  ComPtr<IWICImagingFactory> factory;
  hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                        IID_PPV_ARGS(&factory));
  if (FAILED(hr)) {
    out.Error(L"Windows Imaging Component (WIC) is not available");
    CoUninitialize();
    out.Close();
    return 1;
  }

  if (!cfg.quiet) {
    std::wstring header = std::wstring(L"pljpegli ") + kVersionW + L" | jpegli " +
                          pl::Utf8ToWide(JPEGLI_GIT_REV) + L" | " +
                          DescribeQuality(cfg) + L" | chroma " +
                          pl::Utf8ToWide(cfg.enc.chroma);
    wchar_t pbuf[48];
    swprintf(pbuf, 48, L" | progressive %d", cfg.enc.progressive);
    header += pbuf;
    header += L" | exif ";
    header += cfg.enc.keep_exif ? L"on" : L"off";
    header += L" | icc ";
    header += cfg.enc.keep_icc ? L"on" : L"off";
    header += L" | xmp ";
    header += cfg.enc.keep_xmp ? L"on" : L"off";
    if (!cfg.outdir.empty()) header += L" | outdir " + cfg.outdir;
    if (cfg.verbose) {
      header += L" | temp suffixes ";
      for (size_t i = 0; i < cfg.temp_suffixes.size(); ++i) {
        if (i) header += L", ";
        header += cfg.temp_suffixes[i];
      }
    }
    out.Info(header);
  }

  // Progress display:
  //  - console available: one-line bar for 2 or more inputs (see Output)
  //  - no console and stdout/stderr not redirected to pipes/files (e.g.
  //    launched from PhotoLab): small topmost window, also for a single
  //    input (animated bar). Redirected runs (pipes, files, CI) never
  //    create the window.
  const bool show_console_progress =
      cfg.progress && !cfg.quiet && out.has_console() && inputs.size() >= 2;
  const bool show_window_progress = cfg.progress && !cfg.quiet &&
                                    !out.is_console_attached() &&
                                    !out.has_redirected_stdio();
  pl::ProgressWindow progress_window;
  if (show_window_progress) {
    progress_window.Start(std::wstring(kToolName) + L" " + kVersionW,
                          inputs.size());
  }
  if (show_console_progress) out.BeginProgress((int)inputs.size());
  std::vector<std::wstring> failures;
  int ok_count = 0;
  for (size_t idx = 0; idx < inputs.size(); ++idx) {
    if (show_console_progress) out.UpdateProgress((int)idx);
    const auto& input = inputs[idx];
    std::wstring err;
    bool ok = false;
    try {
      ok = ProcessFile(factory.Get(), input, cfg, &out, &err);
    } catch (const std::exception& e) {
      err = L"unexpected error: " + pl::Utf8ToWide(e.what());
    } catch (...) {
      err = L"unexpected error";
    }
    if (ok) {
      ++ok_count;
    } else {
      std::wstring msg = input + L": " + err;
      failures.push_back(msg);
      out.Error(msg);
    }
    if (show_window_progress) progress_window.Update(idx + 1);
  }
  if (show_console_progress) out.EndProgress();
  if (show_window_progress) progress_window.Close();

  factory.Reset();
  CoUninitialize();

  if (!failures.empty()) {
    if (!out.has_console() && cfg.gui_errors) {
      std::wstring msg = L"pljpegli could not process " +
                         std::to_wstring(failures.size()) + L" file(s):\n\n";
      size_t shown = std::min<size_t>(failures.size(), 5);
      for (size_t i = 0; i < shown; ++i) msg += failures[i] + L"\n";
      if (failures.size() > shown) msg += L"...\n";
      MessageBoxW(nullptr, msg.c_str(), kToolName,
                  MB_ICONERROR | MB_OK | MB_SETFOREGROUND);
    }
    out.Close();
    return 1;
  }
  if (cfg.verbose && !cfg.quiet) {
    out.Info(L"done: " + std::to_wstring(ok_count) + L" file(s) encoded");
  }
  out.Close();
  return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  int rc = 1;
  if (argv) {
    try {
      rc = Run(argc, argv);
    } catch (...) {
      rc = 1;
    }
    LocalFree(argv);
  }
  return rc;
}
