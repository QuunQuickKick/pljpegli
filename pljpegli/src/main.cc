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
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <exception>
#include <filesystem>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "common.h"
#include "encode.h"
#include "win_decode.h"
#include "pl/atomic_write.h"
#include "pl/console.h"
#include "pl/exif.h"
#include "pl/iptc.h"
#include "pl/job.h"
#include "pl/path.h"
#include "pl/progress_window.h"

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

using pl::AddSuffixUnique;
using pl::AnalyzeName;
using pl::ExeDir;
using pl::ExpandEnv;
using pl::FileExists;
using pl::HumanSize;
using pl::InsertCounter;
using pl::IsValidNameSuffix;
using pl::NameInfo;
using pl::NormalizeSuffixes;
using pl::Output;
using pl::ParseBool;
using pl::ParseIntRange;
using pl::PathsEquivalent;
using pl::ReadTextFile;
using pl::SplitSuffixList;
using pl::WriteFileAtomic;
using pl::WriteResult;
using pl::ParseFloatRange;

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
  // Number of input files processed concurrently. 0 = automatic, 1 = sequential.
  int jobs = 0;
};

constexpr size_t kMaxAutoJobs = 4;

size_t ResolveJobCount(int configured, size_t input_count) {
  if (input_count == 0) return 0;
  size_t jobs = configured > 0
                    ? (size_t)configured
                    : std::min<size_t>(
                          (size_t)std::thread::hardware_concurrency(),
                          kMaxAutoJobs);
  if (jobs == 0) jobs = 1;
  if (jobs > 256) jobs = 256;
  return std::min(jobs, input_count);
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
      L"      --no-iptc          Do not copy IPTC metadata\r\n"
      L"\r\n"
      L"Output options:\r\n"
      L"  -o, --out DIR          Output directory (default: same folder as INPUT)\r\n"
      L"      --suffix STR       Suffix added to the base name (default: _jpegli)\r\n"
      L"      --overwrite        Overwrite existing output files (default)\r\n"
      L"      --no-overwrite     Choose a unique name instead of overwriting\r\n"
      L"      --delete-temp      Delete intermediate inputs (temp_suffixes) after success (default)\r\n"
      L"      --keep-temp        Keep the PhotoLab intermediate input files\r\n"
      L"      --temp-suffix STR  Also treat files ending in STR as intermediate (repeatable)\r\n"
      L"      --jobs N           Input files processed concurrently (0 = auto, default 0)\r\n"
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
    } else if (key == L"keep_iptc") {
      if (pl::ParseBool(value, &b)) cfg->enc.keep_iptc = b;
      else warnings->push_back(L"invalid boolean value for keep_iptc: " + value);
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
    } else if (key == L"jobs") {
      if (ParseIntRange(value, 0, 256, &iv)) cfg->jobs = iv;
      else warnings->push_back(L"invalid jobs value: " + value);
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

std::wstring ChooseOutputPath(const std::wstring& input, const Config& cfg) {
  return pl::ChooseOutputPath(input, cfg.outdir, cfg.suffix, L".jpg",
                              L"_jpegli", cfg.temp_suffixes);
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
                 const Config& cfg, Output* out,
                 pl::OutputReservations* reserved,
                 std::mutex* write_mutex, std::wstring* error) {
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

  if (cfg.enc.keep_exif && !img.exif.empty()) {
    if (img.exif.size() > 65533) {
      meta_warnings.push_back(
          "EXIF metadata is too large for a JPEG APP1 segment; EXIF was "
          "skipped");
      img.exif.clear();
    } else if (!pl::IsValidExifPayload(img.exif)) {
      meta_warnings.push_back("EXIF metadata is malformed; EXIF was skipped");
      img.exif.clear();
    }
  }
  if (cfg.enc.keep_xmp && img.xmp.size() > pl::kMaxJpegXmpBytes &&
      pl::FitXmpPacketByTrimmingPadding(&img.xmp, pl::kMaxJpegXmpBytes)) {
    meta_warnings.push_back(
        "XMP padding was trimmed to fit the JPEG APP1 segment");
  }
  if (cfg.enc.keep_iptc && !img.iptc.empty()) {
    std::vector<uint8_t> payload;
    if (!pl::BuildIptcPhotoshopApp13Payload(img.iptc, &payload)) {
      meta_warnings.push_back(
          "IPTC data is too large for a JPEG APP13 segment; IPTC was skipped");
      img.iptc.clear();
    }
  }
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
  std::wstring busy_note;
  WriteResult wr = WriteResult::kError;
  {
    // The final name choice, write and reservation form one atomic batch
    // operation. Encode/decode above still run concurrently between workers.
    std::lock_guard<std::mutex> lock(*write_mutex);
    auto write_fresh = [&](int start) -> bool {
      for (int n = start; n < 10000; ++n) {
        output = (n == 0) ? base : InsertCounter(base, n);
        if (reserved->Contains(output)) continue;
        wr = WriteFileAtomic(output, jpeg, false, &werr);
        if (wr != WriteResult::kExists) return true;
      }
      return false;
    };
    if (cfg.overwrite && !reserved->Contains(base)) {
      wr = WriteFileAtomic(base, jpeg, true, &werr);
      if (wr == WriteResult::kBusy) {
        // The existing output file is in use or read-only and cannot be
        // replaced. Keep the export working by choosing the next -1, -2, ...
        // name instead of failing.
        if (!write_fresh(1)) {
          *error = L"cannot find a unique output file name for " + base;
          return false;
        }
        if (wr == WriteResult::kOk) {
          busy_note = L"note: " + fs::path(base).filename().wstring() +
                      L" could not be replaced (in use or read-only); saved as " +
                      fs::path(output).filename().wstring();
        }
      }
    } else {
      // No-overwrite, or the base name would collide with another input or an
      // output already produced in this batch: never replace the destination.
      if (!write_fresh(0)) {
        *error = L"cannot find a unique output file name for " + base;
        return false;
      }
    }
    if (wr != WriteResult::kOk) {
      *error = L"cannot write " + output + L": " + werr;
      return false;
    }
    reserved->Add(output);
  }
  if (!busy_note.empty()) out->Info(busy_note);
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
    msg += L" | IPTC ";
    msg += (cfg.enc.keep_iptc && !img.iptc.empty()) ? L"yes" : L"no";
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
  bool no_iptc = false;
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
  bool has_jobs = false;
  int jobs = 1;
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
    } else if (a == L"--no-iptc") {
      ov.no_iptc = true;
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
    } else if (a == L"--jobs") {
      if (need_value(&i, a, &value)) {
        int n = 0;
        if (ParseIntRange(value, 0, 256, &n)) {
          ov.has_jobs = true;
          ov.jobs = n;
        } else {
          arg_errors.push_back(L"invalid jobs value: " + value);
        }
      }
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
  if (ov.no_iptc) cfg.enc.keep_iptc = false;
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
  if (ov.has_jobs) cfg.jobs = ov.jobs;

  Output out;
  out.Init(kToolName, cfg.log);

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
    if (!out.has_console() && cfg.gui_errors) {
      pl::ShowMessageBox(kToolName, L"COM initialization failed.", true);
    }
    out.Close();
    return 1;
  }
  ComPtr<IWICImagingFactory> factory;
  hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                        IID_PPV_ARGS(&factory));
  if (FAILED(hr)) {
    out.Error(L"Windows Imaging Component (WIC) is not available");
    if (!out.has_console() && cfg.gui_errors) {
      pl::ShowMessageBox(
          kToolName, L"Windows Imaging Component (WIC) is not available.",
          true);
    }
    CoUninitialize();
    out.Close();
    return 1;
  }

  const size_t effective_jobs = ResolveJobCount(cfg.jobs, inputs.size());
  if (!cfg.quiet) {
    std::wstring header = std::wstring(L"pljpegli ") + kVersionW + L" | jpegli " +
                          pl::Utf8ToWide(JPEGLI_GIT_REV) + L" | " +
                          DescribeQuality(cfg) + L" | chroma " +
                          pl::Utf8ToWide(cfg.enc.chroma);
    wchar_t pbuf[48];
    swprintf(pbuf, 48, L" | progressive %d", cfg.enc.progressive);
    header += pbuf;
    if (effective_jobs > 1) {
      swprintf(pbuf, 48, L" | jobs %zu", effective_jobs);
      header += pbuf;
    }
    header += L" | exif ";
    header += cfg.enc.keep_exif ? L"on" : L"off";
    header += L" | icc ";
    header += cfg.enc.keep_icc ? L"on" : L"off";
    header += L" | xmp ";
    header += cfg.enc.keep_xmp ? L"on" : L"off";
    header += L" | iptc ";
    header += cfg.enc.keep_iptc ? L"on" : L"off";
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
  pl::OutputReservations reserved(inputs);
  std::vector<std::wstring> failures;
  int ok_count = 0;
  std::mutex write_mutex;
  if (effective_jobs <= 1) {
    for (size_t idx = 0; idx < inputs.size(); ++idx) {
      if (show_console_progress) out.UpdateProgress((int)idx);
      const auto& input = inputs[idx];
      std::wstring err;
      bool ok = false;
      try {
        ok = ProcessFile(factory.Get(), input, cfg, &out, &reserved,
                         &write_mutex, &err);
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
  } else {
    std::atomic<size_t> next{0};
    std::atomic<int> ok_atomic{0};
    std::mutex failures_mutex;
    std::mutex progress_mutex;
    size_t progress_done = 0;
    auto report_done = [&]() {
      std::lock_guard<std::mutex> lock(progress_mutex);
      ++progress_done;
      if (show_console_progress) out.UpdateProgress((int)progress_done);
      if (show_window_progress) progress_window.Update(progress_done);
    };
    auto worker_fn = [&]() {
      const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      const bool co_ready = SUCCEEDED(co_hr);
      ComPtr<IWICImagingFactory> worker_factory;
      std::wstring setup_error;
      if (!co_ready) {
        setup_error = L"COM initialization failed";
      } else if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                         CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(&worker_factory)))) {
        setup_error = L"Windows Imaging Component (WIC) is not available";
      }
      for (;;) {
        const size_t idx = next.fetch_add(1);
        if (idx >= inputs.size()) break;
        const auto& input = inputs[idx];
        std::wstring err = setup_error;
        bool ok = false;
        if (setup_error.empty()) {
          try {
            ok = ProcessFile(worker_factory.Get(), input, cfg, &out,
                             &reserved, &write_mutex, &err);
          } catch (const std::exception& e) {
            err = L"unexpected error: " + pl::Utf8ToWide(e.what());
          } catch (...) {
            err = L"unexpected error";
          }
        }
        if (ok) {
          ok_atomic.fetch_add(1);
        } else {
          std::wstring msg = input + L": " + err;
          {
            std::lock_guard<std::mutex> lock(failures_mutex);
            failures.push_back(msg);
          }
          out.Error(msg);
        }
        report_done();
      }
      if (co_ready) CoUninitialize();
    };
    std::vector<std::thread> workers;
    try {
      workers.reserve(effective_jobs);
      for (size_t i = 0; i < effective_jobs; ++i) {
        workers.emplace_back(worker_fn);
      }
    } catch (...) {
      // Keep going with whatever workers started; if none did, use this
      // thread so every input is still processed.
    }
    if (workers.empty()) worker_fn();
    for (auto& worker : workers) worker.join();
    ok_count = ok_atomic.load();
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
