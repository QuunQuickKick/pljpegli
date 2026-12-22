// pljpegli: DxO PhotoLab friendly jpegli front-end.
//
// PhotoLab's "Export to application" renders the selected images (typically
// 16-bit TIFF or PNG) and launches this executable with the temporary file
// paths. pljpegli decodes them through Windows Imaging Component (TIFF, PNG,
// JPEG, ...), keeps the embedded ICC profile and EXIF metadata, and encodes
// the result with Google's jpegli.

#include <windows.h>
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
#include <filesystem>
#include <string>
#include <vector>

#include "common.h"
#include "encode.h"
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

void WriteHandle(HANDLE h, const std::wstring& s) {
  if (!h || s.empty()) return;
  DWORD written = 0;
  DWORD mode = 0;
  if (GetConsoleMode(h, &mode)) {
    WriteConsoleW(h, s.data(), (DWORD)s.size(), &written, nullptr);
  } else {
    std::string u = pl::WideToUtf8(s);
    WriteFile(h, u.data(), (DWORD)u.size(), &written, nullptr);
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
  void Init(bool want_log) {
    h_out_ = GetStdHandle(STD_OUTPUT_HANDLE);
    h_err_ = GetStdHandle(STD_ERROR_HANDLE);
    if (!IsUsableHandle(h_out_)) h_out_ = nullptr;
    if (!IsUsableHandle(h_err_)) h_err_ = nullptr;
    if (!h_out_ && !h_err_) {
      if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        h_out_ = CreateFileW(L"CONOUT$", GENERIC_WRITE,
                             FILE_SHARE_WRITE | FILE_SHARE_READ, nullptr,
                             OPEN_EXISTING, 0, nullptr);
        if (h_out_ == INVALID_HANDLE_VALUE) h_out_ = nullptr;
        h_err_ = h_out_;
      }
    }
    has_console_ = (h_out_ != nullptr || h_err_ != nullptr);
    if (want_log) OpenLog();
  }

  bool has_console() const { return has_console_; }

  void Info(const std::wstring& msg) {
    if (h_out_) WriteHandle(h_out_, msg + L"\r\n");
    WriteLog(L"INFO  " + msg);
  }
  void Error(const std::wstring& msg) {
    if (h_err_) WriteHandle(h_err_, L"error: " + msg + L"\r\n");
    WriteLog(L"ERROR " + msg);
  }
  void Raw(const std::wstring& msg) {
    if (h_out_) WriteHandle(h_out_, msg);
  }

  void Close() {
    if (log_) {
      fclose(log_);
      log_ = nullptr;
    }
  }

 private:
  void OpenLog() {
    wchar_t local[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    fs::path dir;
    if (n > 0 && n < MAX_PATH) {
      dir = fs::path(local) / L"pljpegli";
    } else {
      dir = fs::temp_directory_path() / L"pljpegli";
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    fs::path file = dir / L"pljpegli.log";
    try {
      if (fs::exists(file, ec) && fs::file_size(file, ec) > kMaxLogSize) {
        fs::path old = dir / L"pljpegli.log.old";
        fs::remove(old, ec);
        fs::rename(file, old, ec);
      }
    } catch (...) {
    }
    _wfopen_s(&log_, file.c_str(), L"ab");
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
    } else if (key == L"suffix") {
      cfg->suffix = value;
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
  if (SamePath(candidate, input)) {
    candidate = (dir / (stem + L"_jpegli.jpg")).wstring();
  }
  if (!cfg.overwrite) {
    int n = 1;
    while (FileExists(candidate) && n < 10000) {
      wchar_t num[16];
      swprintf(num, 16, L"-%d", n++);
      candidate = (dir / (stem + num + L".jpg")).wstring();
    }
  }
  return candidate;
}

bool WriteFileAtomic(const std::wstring& path, const std::vector<uint8_t>& data,
                     std::wstring* err) {
  std::error_code ec;
  fs::path parent = fs::path(path).parent_path();
  if (!parent.empty() && !fs::exists(parent, ec)) {
    fs::create_directories(parent, ec);
    if (ec) {
      *err = L"cannot create output directory " + parent.wstring();
      return false;
    }
  }
  wchar_t pid[16];
  swprintf(pid, 16, L".tmp%lu", (unsigned long)GetCurrentProcessId());
  std::wstring tmp = path + pid;
  HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    *err = L"cannot create output file (error " + std::to_wstring(GetLastError()) + L")";
    return false;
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
  CloseHandle(h);
  if (!ok) {
    DeleteFileW(tmp.c_str());
    *err = L"failed while writing the output file";
    return false;
  }
  if (!MoveFileExW(tmp.c_str(), path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DWORD e = GetLastError();
    DeleteFileW(tmp.c_str());
    *err = L"cannot move output file into place (error " + std::to_wstring(e) + L")";
    return false;
  }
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
  if (!pl::DecodeImageWithWic(factory, input, &img, &derr)) {
    *error = L"cannot decode image: " + derr;
    return false;
  }
  fs::path in_path(input);
  NameInfo ni = AnalyzeName(in_path.stem().wstring(), cfg.temp_suffixes);
  std::wstring output = ChooseOutputPath(input, cfg);

  std::vector<uint8_t> jpeg;
  std::string eerr;
  if (!pl::EncodeJpegli(img, cfg.enc, &jpeg, &eerr)) {
    *error = L"jpegli encoding failed: " + pl::Utf8ToWide(eerr);
    return false;
  }
  std::wstring werr;
  if (!WriteFileAtomic(output, jpeg, &werr)) {
    *error = L"cannot write " + output + L": " + werr;
    return false;
  }
  bool temp_deleted = false;
  std::wstring cleanup_note;
  if (ni.is_temp && cfg.delete_temp && !SamePath(input, output)) {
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
        ov.has_suffix = true;
        ov.suffix = value;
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

  std::vector<std::wstring> failures;
  int ok_count = 0;
  for (const auto& input : inputs) {
    std::wstring err;
    if (ProcessFile(factory.Get(), input, cfg, &out, &err)) {
      ++ok_count;
    } else {
      std::wstring msg = input + L": " + err;
      failures.push_back(msg);
      out.Error(msg);
    }
  }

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
    rc = Run(argc, argv);
    LocalFree(argv);
  }
  return rc;
}
