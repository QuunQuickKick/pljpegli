// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "pl/atomic_write.h"
#include "pl/exif.h"
#include "pl/file_io.h"
#include "pl/job.h"
#include "pl/path.h"
#include "pl/text.h"
#include "pl/wic.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      ++g_failures;                                                        \
    }                                                                      \
  } while (0)

class TempDir {
 public:
  TempDir() {
    wchar_t base[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, base);
    std::wstring name = (n > 0 && n < MAX_PATH) ? base : L".";
    name += L"plcommon-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64());
    path_ = fs::path(name);
    std::error_code ec;
    fs::create_directories(path_, ec);
    CHECK(!ec);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }
  const fs::path& path() const { return path_; }
  std::wstring file(const std::wstring& name) const {
    return (path_ / name).wstring();
  }

 private:
  fs::path path_;
};

bool WriteBytes(const std::wstring& path, const std::vector<uint8_t>& bytes) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  bool ok = bytes.empty() ||
            (WriteFile(h, bytes.data(), (DWORD)bytes.size(), &written, nullptr) &&
             written == bytes.size());
  CloseHandle(h);
  return ok;
}

std::vector<uint8_t> ReadAll(const std::wstring& path) {
  std::vector<uint8_t> out;
  pl::ReadWholeFile(path, &out, 1u << 20);
  return out;
}

void TestText() {
  const std::wstring jp = L"写真テスト";
  CHECK(pl::Utf8ToWide(pl::WideToUtf8(jp)) == jp);
  CHECK(pl::WideToUtf8(L"") == "");
  CHECK(pl::Utf8ToWide("") == L"");

  CHECK(pl::Trim(L" \t\uFEFFabc \r\n") == L"abc");
  CHECK(pl::ToLower(L"AbC") == L"abc");
  CHECK(pl::StartsWithNoCase(L"PhotoLab", L"photo"));
  CHECK(!pl::StartsWithNoCase(L"Photo", L"photoLab"));
  CHECK(pl::EndsWithNoCase(L"IMG_DxO", L"_dxo"));
  CHECK(!pl::EndsWithNoCase(L"_DxO", L"longer"));

  bool b = false;
  CHECK(pl::ParseBool(L" TRUE ", &b) && b);
  CHECK(pl::ParseBool(L"off", &b) && !b);
  CHECK(!pl::ParseBool(L"maybe", &b));

  int i = 0;
  CHECK(pl::ParseIntRange(L"12", 0, 100, &i) && i == 12);
  CHECK(!pl::ParseIntRange(L"101", 0, 100, &i));
  CHECK(!pl::ParseIntRange(L"", 0, 100, &i));
  CHECK(!pl::ParseIntRange(L"12x", 0, 100, &i));

  float f = 0.0f;
  CHECK(pl::ParseFloatRange(L"1.5", 0.0, 2.0, &f) && f > 1.49f && f < 1.51f);
  CHECK(!pl::ParseFloatRange(L"nan", 0.0, 2.0, &f));
  CHECK(!pl::ParseFloatRange(L"3", 0.0, 2.0, &f));

  CHECK(pl::HumanSize(999) == L"999 B");
  CHECK(pl::HumanSize(1024) == L"1.0 KB");
  CHECK(pl::HumanSize(1024u * 1024u) == L"1.00 MB");
}

void TestFileIo() {
  TempDir dir;
  const std::wstring p = dir.file(L"data.bin");
  std::vector<uint8_t> data;
  for (int i = 0; i < 256; ++i) data.push_back((uint8_t)i);
  CHECK(WriteBytes(p, data));

  std::vector<uint8_t> got;
  CHECK(pl::ReadWholeFile(p, &got, 256));
  CHECK(got == data);
  CHECK(!pl::ReadWholeFile(p, &got, 255));
  CHECK(!pl::ReadWholeFile(dir.file(L"missing.bin"), &got, 10));

  CHECK(pl::ReadFilePrefix(p, 10, &got));
  CHECK(got.size() == 10 && got[0] == 0 && got[9] == 9);
  CHECK(pl::ReadFilePrefix(p, 1000, &got));
  CHECK(got == data);
  CHECK(!pl::ReadFilePrefix(dir.file(L"missing.bin"), 10, &got));

  CHECK(pl::ReadFileRange(p, 250, 6, &got));
  CHECK(got.size() == 6 && got[0] == 250 && got[5] == 255);
  CHECK(pl::ReadFileRange(p, 250, 0, &got) && got.empty());
  CHECK(!pl::ReadFileRange(p, 250, 7, &got));

  const std::wstring utf8 = dir.file(L"utf8.ini");
  const std::string bom_utf8 = "\xEF\xBB\xBFkey = value\n";
  CHECK(WriteBytes(utf8, std::vector<uint8_t>(bom_utf8.begin(), bom_utf8.end())));
  bool ok = false;
  CHECK(pl::ReadTextFile(utf8, &ok) == L"key = value\n");
  CHECK(ok);

  const std::wstring utf16 = dir.file(L"utf16.ini");
  std::vector<uint8_t> u16 = {0xFF, 0xFE, 'a', 0, 0x42, 0x30};  // "aあ"
  CHECK(WriteBytes(utf16, u16));
  CHECK(pl::ReadTextFile(utf16, &ok) == L"a\u3042");
  CHECK(ok);
  pl::ReadTextFile(dir.file(L"missing.ini"), &ok);
  CHECK(!ok);
}

void TestPath() {
  std::vector<std::wstring> exts = {L"_DxO", L"_openWith"};
  pl::NormalizeSuffixes(&exts);
  CHECK(exts[0] == L"_openWith" && exts[1] == L"_DxO");

  auto split = pl::SplitSuffixList(L"a, b;c  d");
  CHECK(split.size() == 4 && split[0] == L"a" && split[3] == L"d");
  pl::AddSuffixUnique(&exts, L"_dxo");
  CHECK(exts.size() == 2);
  CHECK(pl::IsValidNameSuffix(L"_avif"));
  CHECK(!pl::IsValidNameSuffix(L"a/b"));
  CHECK(pl::InsertCounter(L"C:\\out\\a.avif", 2) == L"C:\\out\\a-2.avif");
  CHECK(pl::InsertCounter(L"noext", 1) == L"noext-1");

  pl::NameInfo ni = pl::AnalyzeName(L"IMG_0001.ARW_DxO", {L"_DxO"});
  CHECK(ni.is_temp && ni.base_stem == L"IMG_0001");
  ni = pl::AnalyzeName(L"photo_openWith_DxO", {L"_DxO", L"_openWith"});
  CHECK(ni.is_temp && ni.base_stem == L"photo");
  ni = pl::AnalyzeName(L"photo", {L"_DxO"});
  CHECK(!ni.is_temp && ni.base_stem == L"photo");

  TempDir dir;
  const std::wstring input = dir.file(L"photo.tif");
  const std::wstring avif =
      pl::ChooseOutputPath(input, L"", L"_avif", L".avif", L"_avif", {L"_DxO"});
  CHECK(avif == dir.file(L"photo_avif.avif"));
  const std::wstring same =
      pl::ChooseOutputPath(input, L"", L"", L".tif", L"_copy", {L"_DxO"});
  CHECK(same == dir.file(L"photo_copy.tif"));
  const std::wstring outdir =
      pl::ChooseOutputPath(dir.file(L"x_DxO.tif"), dir.file(L"out"),
                           L"_avif", L".avif", L"_avif", {L"_DxO"});
  CHECK(outdir == dir.file(L"out") + L"\\x_avif.avif");
  const std::wstring empty =
      pl::ChooseOutputPath(input, L"", L"", L".avif", L"_avif", {L"_DxO"});
  CHECK(empty == dir.file(L"photo.avif"));

  CHECK(WriteBytes(input, {1}));
  CHECK(pl::FileExists(input));
  CHECK(!pl::FileExists(dir.path().wstring()));
  CHECK(pl::PathsEquivalent(input, input));
  std::wstring rel = L".\\photo.tif";
  wchar_t old[MAX_PATH];
  DWORD n = GetCurrentDirectoryW(MAX_PATH, old);
  CHECK(n > 0 && n < MAX_PATH);
  CHECK(SetCurrentDirectoryW(dir.path().c_str()));
  CHECK(pl::PathsEquivalent(rel, input));
  CHECK(SetCurrentDirectoryW(old));
  CHECK(!pl::PathsEquivalent(input, dir.file(L"other.tif")));
}

void TestAtomicWrite() {
  TempDir dir;
  const std::wstring target = dir.file(L"out.bin");
  std::wstring err;
  CHECK(pl::WriteFileAtomic(target, {1, 2, 3}, true, &err) == pl::WriteResult::kOk);
  CHECK(ReadAll(target) == std::vector<uint8_t>({1, 2, 3}));
  CHECK(pl::WriteFileAtomic(target, {9, 9}, true, &err) == pl::WriteResult::kOk);
  CHECK(ReadAll(target) == std::vector<uint8_t>({9, 9}));

  CHECK(pl::WriteFileAtomic(target, {7}, false, &err) == pl::WriteResult::kExists);
  CHECK(ReadAll(target) == std::vector<uint8_t>({9, 9}));
  const std::wstring fresh = dir.file(L"fresh.bin");
  CHECK(pl::WriteFileAtomic(fresh, {4, 5}, false, &err) == pl::WriteResult::kOk);
  CHECK(ReadAll(fresh) == std::vector<uint8_t>({4, 5}));

  // A read-only destination cannot be replaced; the existing file stays intact.
  CHECK(SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_READONLY));
  CHECK(pl::WriteFileAtomic(target, {8}, true, &err) == pl::WriteResult::kBusy);
  CHECK(ReadAll(target) == std::vector<uint8_t>({9, 9}));
  CHECK(SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_NORMAL));

  // A destination held open without delete sharing is reported as busy.
  HANDLE lock = CreateFileW(target.c_str(), GENERIC_READ, 0, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  CHECK(lock != INVALID_HANDLE_VALUE);
  if (lock != INVALID_HANDLE_VALUE) {
    CHECK(pl::WriteFileAtomic(target, {6}, true, &err) ==
          pl::WriteResult::kBusy);
    CloseHandle(lock);
  }
  CHECK(ReadAll(target) == std::vector<uint8_t>({9, 9}));

  // No temporary files may be left behind after success or failure.
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator(dir.path())) {
    if (entry.path().filename().wstring().find(L".tmp-") !=
        std::wstring::npos) {
      ++count;
    }
  }
  CHECK(count == 0);

  // The parent directory is created on demand.
  const std::wstring nested = dir.file(L"a\\b\\out.bin");
  CHECK(pl::WriteFileAtomic(nested, {1}, true, &err) == pl::WriteResult::kOk);
  CHECK(ReadAll(nested) == std::vector<uint8_t>({1}));
}

void TestExifAndMetadata() {
  // Minimal Exif APP1 payload with Orientation (274) = 6, little endian TIFF.
  std::vector<uint8_t> exif = {
      'E', 'x', 'i', 'f', 0, 0,
      'I', 'I', 42, 0, 8, 0, 0, 0,       // TIFF header, IFD0 at 8
      1, 0,                              // one IFD0 entry
      0x12, 0x01, 3, 0, 1, 0, 0, 0,      // tag 274, SHORT, count 1
      6, 0, 0, 0,                        // value 6
      0, 0, 0, 0};                       // next IFD = none
  CHECK(pl::ExifOrientation(exif) == 6);
  CHECK(pl::IsValidExifPayload(exif));
  CHECK(pl::ExifOrientation(std::vector<uint8_t>{1, 2, 3}) == 1);
  CHECK(!pl::IsValidExifPayload(std::vector<uint8_t>{1, 2, 3}));
  std::vector<uint8_t> bad = exif;
  bad[6] = 'X';
  CHECK(pl::ExifOrientation(bad) == 1);
  CHECK(!pl::IsValidExifPayload(bad));
  // A valid TIFF header with an IFD0 offset outside the payload is rejected.
  std::vector<uint8_t> bad_ifd = exif;
  bad_ifd[6 + 4] = 0xFF;
  bad_ifd[6 + 5] = 0xFF;
  CHECK(!pl::IsValidExifPayload(bad_ifd));

  auto app1 = [](const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> out = {0xFF, 0xE1};
    size_t len = payload.size() + 2;
    out.push_back((uint8_t)(len >> 8));
    out.push_back((uint8_t)len);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
  };
  std::vector<uint8_t> jpeg = {0xFF, 0xD8};
  auto exif_seg = app1(exif);
  jpeg.insert(jpeg.end(), exif_seg.begin(), exif_seg.end());
  const std::string xmp_ns = "http://ns.adobe.com/xap/1.0/";
  std::vector<uint8_t> xmp_payload(xmp_ns.begin(), xmp_ns.end());
  xmp_payload.push_back(0);
  const std::string xmp = "<x:xmpmeta/>";
  xmp_payload.insert(xmp_payload.end(), xmp.begin(), xmp.end());
  auto xmp_seg = app1(xmp_payload);
  jpeg.insert(jpeg.end(), xmp_seg.begin(), xmp_seg.end());
  std::vector<uint8_t> icc_payload = {'I', 'C', 'C', '_', 'P', 'R', 'O',
                                      'F', 'I', 'L', 'E', 0, 1, 2, 3};
  std::vector<uint8_t> icc_seg = {0xFF, 0xE2, 0, (uint8_t)(icc_payload.size() + 2)};
  icc_seg.insert(icc_seg.end(), icc_payload.begin(), icc_payload.end());
  jpeg.insert(jpeg.end(), icc_seg.begin(), icc_seg.end());
  jpeg.insert(jpeg.end(), {0xFF, 0xD9});

  pl::JpegMarkerPresence present = pl::ScanJpegMarkers(jpeg);
  CHECK(present.exif && present.xmp && present.icc);
  pl::JpegMarkerPresence absent =
      pl::ScanJpegMarkers(std::vector<uint8_t>{0xFF, 0xD8, 0xFF, 0xD9});
  CHECK(!absent.exif && !absent.xmp && !absent.icc);

  TempDir dir;
  const std::wstring path = dir.file(L"meta.jpg");
  CHECK(WriteBytes(path, jpeg));
  std::vector<uint8_t> out_exif, out_xmp;
  std::vector<std::string> warnings;
  pl::ExtractMetadataFromJpegFile(path, &out_exif, &out_xmp, &warnings);
  CHECK(out_exif == exif);
  CHECK(std::string(out_xmp.begin(), out_xmp.end()) == xmp);
  CHECK(warnings.empty());
}

void TestBatchReservations() {
  TempDir dir;
  const std::wstring input = dir.file(L"input.tif");
  const std::wstring output = dir.file(L"input_heic.heic");
  const std::wstring alternate = dir.file(L"input_heic-1.heic");
  CHECK(WriteBytes(input, {1, 2, 3}));

  pl::OutputReservations reserved({input});
  CHECK(reserved.Contains(input));
  CHECK(reserved.Contains(dir.file(L"INPUT.TIF")));
  CHECK(!reserved.Contains(output));

  // A path reserved before it exists is still protected afterwards.
  reserved.Add(alternate);
  CHECK(reserved.Contains(alternate));
  CHECK(!reserved.Contains(dir.file(L"other.heic")));

  // Outputs produced earlier in the batch join the reserved set.
  reserved.Add(output);
  CHECK(WriteBytes(output, {4, 5}));
  CHECK(reserved.Contains(output));
  CHECK(reserved.Contains(dir.file(L"INPUT_HEIC.HEIC")));

  // Hard links to a protected input are recognized by file identity.
  const std::wstring link = dir.file(L"alias.tif");
  if (CreateHardLinkW(link.c_str(), input.c_str(), nullptr)) {
    CHECK(reserved.Contains(link));
  }
}

void TestWicHelpers() {
  CHECK(pl::IsWicGrayPixelFormat(GUID_WICPixelFormat8bppGray));
  CHECK(pl::IsWicGrayPixelFormat(GUID_WICPixelFormat4bppGray));
  CHECK(!pl::IsWicGrayPixelFormat(GUID_WICPixelFormat32bppBGRA));
  CHECK(pl::IsWicDeepPixelFormat(GUID_WICPixelFormat64bppBGRA));
  CHECK(pl::IsWicDeepPixelFormat(GUID_WICPixelFormat48bppBGR));
  CHECK(pl::IsWicDeepPixelFormat(GUID_WICPixelFormat32bppR10G10B10A2));
  CHECK(!pl::IsWicDeepPixelFormat(GUID_WICPixelFormat24bppRGB));
  CHECK(!pl::IsWicDeepPixelFormat(GUID_WICPixelFormat8bppGray));

  TempDir dir;
  auto write_png = [&](const std::wstring& name, uint8_t color_type) {
    std::vector<uint8_t> png(33, 0);
    const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    std::memcpy(png.data(), sig, 8);
    png[8] = 0;
    png[9] = 0;
    png[10] = 0;
    png[11] = 13;
    std::memcpy(png.data() + 12, "IHDR", 4);
    png[24] = 16;
    png[25] = color_type;
    const std::wstring path = dir.file(name);
    CHECK(WriteBytes(path, png));
    return path;
  };
  CHECK(pl::ProbeWicGrayscaleHint(write_png(L"gray.png", 0)) ==
        pl::WicGrayscaleHint::kGray);
  CHECK(pl::ProbeWicGrayscaleHint(write_png(L"graya.png", 4)) ==
        pl::WicGrayscaleHint::kGray);
  CHECK(pl::ProbeWicGrayscaleHint(write_png(L"rgb.png", 2)) ==
        pl::WicGrayscaleHint::kColor);

  auto write_tiff = [&](const std::wstring& name, uint16_t photometric) {
    std::vector<uint8_t> tiff(26, 0);
    tiff[0] = 'I';
    tiff[1] = 'I';
    tiff[2] = 42;
    tiff[3] = 0;
    tiff[4] = 8;
    tiff[8] = 1;  // one IFD0 entry
    tiff[10] = 0x06;  // tag 262 = 0x0106, little endian
    tiff[11] = 0x01;
    tiff[12] = 3;  // SHORT
    tiff[14] = 1;  // count = 1
    tiff[18] = (uint8_t)(photometric & 0xFF);
    tiff[19] = (uint8_t)(photometric >> 8);
    const std::wstring path = dir.file(name);
    CHECK(WriteBytes(path, tiff));
    return path;
  };
  CHECK(pl::ProbeWicGrayscaleHint(write_tiff(L"gray.tif", 1)) ==
        pl::WicGrayscaleHint::kGray);
  CHECK(pl::ProbeWicGrayscaleHint(write_tiff(L"rgb.tif", 2)) ==
        pl::WicGrayscaleHint::kColor);
  CHECK(pl::ProbeWicGrayscaleHint(dir.file(L"missing.png")) ==
        pl::WicGrayscaleHint::kUnknown);
}

}  // namespace

int main() {
  TestText();
  TestFileIo();
  TestPath();
  TestAtomicWrite();
  TestExifAndMetadata();
  TestBatchReservations();
  TestWicHelpers();
  if (g_failures != 0) {
    std::fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
  }
  std::printf("all plcommon tests passed\n");
  return 0;
}
