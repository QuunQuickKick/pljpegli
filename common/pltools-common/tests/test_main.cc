// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "pl/atomic_write.h"
#include "pl/console.h"
#include "pl/exif.h"
#include "pl/file_io.h"
#include "pl/iptc.h"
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

// ---------------------------------------------------------------------------
// Synthetic TIFF helpers for direct EXIF extraction tests
// ---------------------------------------------------------------------------

struct TestTiffEntry {
  uint16_t tag = 0;
  uint16_t type = 0;
  uint32_t count = 0;
  std::vector<uint8_t> data;
};

void TestPut16(std::vector<uint8_t>* b, size_t off, uint16_t v, bool le) {
  if (le) {
    (*b)[off] = (uint8_t)(v & 0xFF);
    (*b)[off + 1] = (uint8_t)(v >> 8);
  } else {
    (*b)[off] = (uint8_t)(v >> 8);
    (*b)[off + 1] = (uint8_t)(v & 0xFF);
  }
}

void TestPut32(std::vector<uint8_t>* b, size_t off, uint32_t v, bool le) {
  if (le) {
    (*b)[off] = (uint8_t)(v & 0xFF);
    (*b)[off + 1] = (uint8_t)((v >> 8) & 0xFF);
    (*b)[off + 2] = (uint8_t)((v >> 16) & 0xFF);
    (*b)[off + 3] = (uint8_t)((v >> 24) & 0xFF);
  } else {
    (*b)[off] = (uint8_t)((v >> 24) & 0xFF);
    (*b)[off + 1] = (uint8_t)((v >> 16) & 0xFF);
    (*b)[off + 2] = (uint8_t)((v >> 8) & 0xFF);
    (*b)[off + 3] = (uint8_t)(v & 0xFF);
  }
}

uint16_t TestGet16(const uint8_t* b, size_t off, bool le) {
  if (le) return (uint16_t)(b[off] | ((uint16_t)b[off + 1] << 8));
  return (uint16_t)(((uint16_t)b[off] << 8) | b[off + 1]);
}

uint32_t TestGet32(const uint8_t* b, size_t off, bool le) {
  if (le) {
    return (uint32_t)b[off] | ((uint32_t)b[off + 1] << 8) |
           ((uint32_t)b[off + 2] << 16) | ((uint32_t)b[off + 3] << 24);
  }
  return ((uint32_t)b[off] << 24) | ((uint32_t)b[off + 1] << 16) |
         ((uint32_t)b[off + 2] << 8) | b[off + 3];
}

std::vector<uint8_t> TestBytes16(uint16_t v, bool le) {
  std::vector<uint8_t> b(2, 0);
  TestPut16(&b, 0, v, le);
  return b;
}

std::vector<uint8_t> TestBytes32(uint32_t v, bool le) {
  std::vector<uint8_t> b(4, 0);
  TestPut32(&b, 0, v, le);
  return b;
}

std::vector<uint8_t> TestAscii(const std::string& s) {
  std::vector<uint8_t> b(s.begin(), s.end());
  b.push_back(0);
  return b;
}

std::string TestTrimmed(const std::vector<uint8_t>& data) {
  std::string s(data.begin(), data.end());
  while (!s.empty() && s.back() == '\0') s.pop_back();
  return s;
}

std::vector<uint8_t> TestRational(uint32_t num, uint32_t den, bool le) {
  std::vector<uint8_t> b = TestBytes32(num, le);
  std::vector<uint8_t> d = TestBytes32(den, le);
  b.insert(b.end(), d.begin(), d.end());
  return b;
}

TestTiffEntry TestEntry(uint16_t tag, uint16_t type, uint32_t count,
                        std::vector<uint8_t> data) {
  TestTiffEntry e;
  e.tag = tag;
  e.type = type;
  e.count = count;
  e.data = std::move(data);
  return e;
}

TestTiffEntry TestAsciiEntry(uint16_t tag, const std::string& s) {
  std::vector<uint8_t> b = TestAscii(s);
  const uint32_t count = (uint32_t)b.size();
  return TestEntry(tag, 2, count, std::move(b));
}

void TestSortEntries(std::vector<TestTiffEntry>* v) {
  std::sort(v->begin(), v->end(),
            [](const TestTiffEntry& a, const TestTiffEntry& b) {
              return a.tag < b.tag;
            });
}

uint32_t TestTableSize(const std::vector<TestTiffEntry>& v) {
  return 2 + 12 * (uint32_t)v.size() + 4;
}

uint32_t TestAlign4(uint32_t v) { return (v + 3u) & ~3u; }

// Builds a classic TIFF with IFD0 at offset 8, nested ExifIFD/GPS/Interop and
// an optional IFD1 thumbnail referenced from IFD0's next pointer.
std::vector<uint8_t> BuildSyntheticTiff(bool le,
                                        std::vector<TestTiffEntry> ifd0,
                                        std::vector<TestTiffEntry> exif,
                                        std::vector<TestTiffEntry> gps,
                                        std::vector<TestTiffEntry> interop,
                                        bool with_thumbnail) {
  if (!interop.empty())
    exif.push_back(TestEntry(40965, 4, 1, std::vector<uint8_t>(4, 0)));
  if (!exif.empty())
    ifd0.push_back(TestEntry(34665, 4, 1, std::vector<uint8_t>(4, 0)));
  if (!gps.empty())
    ifd0.push_back(TestEntry(34853, 4, 1, std::vector<uint8_t>(4, 0)));
  std::vector<TestTiffEntry> ifd1;
  if (with_thumbnail) {
    ifd1.push_back(TestEntry(256, 4, 1, TestBytes32(1, le)));
  }
  TestSortEntries(&ifd0);
  TestSortEntries(&exif);
  TestSortEntries(&gps);
  TestSortEntries(&interop);

  const uint32_t ifd0_off = 8;
  uint32_t next = ifd0_off + TestTableSize(ifd0);
  const uint32_t exif_off = exif.empty() ? 0 : next;
  if (!exif.empty()) next += TestTableSize(exif);
  const uint32_t gps_off = gps.empty() ? 0 : next;
  if (!gps.empty()) next += TestTableSize(gps);
  const uint32_t interop_off = interop.empty() ? 0 : next;
  if (!interop.empty()) next += TestTableSize(interop);
  const uint32_t ifd1_off = ifd1.empty() ? 0 : next;
  if (!ifd1.empty()) next += TestTableSize(ifd1);
  uint32_t data_off = TestAlign4(next);

  auto patch = [&](std::vector<TestTiffEntry>* v, uint16_t tag,
                   uint32_t value) {
    for (TestTiffEntry& e : *v) {
      if (e.tag == tag) e.data = TestBytes32(value, le);
    }
  };
  patch(&ifd0, 34665, exif_off);
  patch(&ifd0, 34853, gps_off);
  patch(&exif, 40965, interop_off);

  std::vector<std::pair<TestTiffEntry*, uint32_t>> values;
  auto layout = [&](std::vector<TestTiffEntry>* v) {
    for (TestTiffEntry& e : *v) {
      if (e.data.size() <= 4) continue;
      data_off = TestAlign4(data_off);
      values.push_back({&e, data_off});
      data_off += (uint32_t)e.data.size();
    }
  };
  layout(&ifd0);
  layout(&exif);
  layout(&gps);
  layout(&interop);
  layout(&ifd1);

  std::vector<uint8_t> out(data_off, 0);
  out[0] = le ? 'I' : 'M';
  out[1] = le ? 'I' : 'M';
  TestPut16(&out, 2, 42, le);
  TestPut32(&out, 4, ifd0_off, le);

  auto write_ifd = [&](uint32_t off, const std::vector<TestTiffEntry>& v,
                       uint32_t next_off) {
    if (off == 0) return;
    size_t p = off;
    TestPut16(&out, p, (uint16_t)v.size(), le);
    p += 2;
    for (const TestTiffEntry& e : v) {
      TestPut16(&out, p, e.tag, le);
      TestPut16(&out, p + 2, e.type, le);
      TestPut32(&out, p + 4, e.count, le);
      if (e.data.size() <= 4) {
        std::memcpy(out.data() + p + 8, e.data.data(), e.data.size());
      } else {
        uint32_t value_off = 0;
        for (const auto& item : values) {
          if (item.first == &e) value_off = item.second;
        }
        TestPut32(&out, p + 8, value_off, le);
      }
      p += 12;
    }
    TestPut32(&out, p, next_off, le);
  };
  write_ifd(ifd0_off, ifd0, ifd1_off);
  write_ifd(exif_off, exif, 0);
  write_ifd(gps_off, gps, 0);
  write_ifd(interop_off, interop, 0);
  write_ifd(ifd1_off, ifd1, 0);
  for (const auto& item : values) {
    std::memcpy(out.data() + item.second, item.first->data.data(),
                item.first->data.size());
  }
  return out;
}

struct ExifTestView {
  const uint8_t* tiff = nullptr;
  size_t size = 0;
  bool le = true;
  uint32_t ifd0 = 0;

  bool Init(const std::vector<uint8_t>& exif) {
    if (exif.size() < 6 + 8 || std::memcmp(exif.data(), "Exif\0\0", 6) != 0)
      return false;
    tiff = exif.data() + 6;
    size = exif.size() - 6;
    if (tiff[0] == 'I' && tiff[1] == 'I') {
      le = true;
    } else if (tiff[0] == 'M' && tiff[1] == 'M') {
      le = false;
    } else {
      return false;
    }
    if (TestGet16(tiff, 2, le) != 42) return false;
    ifd0 = TestGet32(tiff, 4, le);
    return ifd0 >= 8 && ifd0 + 2 <= size;
  }

  bool Find(uint32_t ifd_off, uint16_t tag, uint16_t* type, uint32_t* count,
            std::vector<uint8_t>* data) const {
    if (ifd_off + 2 > size) return false;
    const uint32_t n = TestGet16(tiff, ifd_off, le);
    for (uint32_t i = 0; i < n; ++i) {
      const size_t e = ifd_off + 2 + (size_t)i * 12;
      if (e + 12 > size) return false;
      if (TestGet16(tiff, e, le) != tag) continue;
      const uint16_t t = TestGet16(tiff, e + 2, le);
      const uint32_t c = TestGet32(tiff, e + 4, le);
      size_t ts = 1;
      switch (t) {
        case 3:
        case 8:
          ts = 2;
          break;
        case 4:
        case 9:
        case 11:
          ts = 4;
          break;
        case 5:
        case 10:
        case 12:
          ts = 8;
          break;
        default:
          ts = 1;
          break;
      }
      const size_t bytes = (size_t)c * ts;
      if (bytes <= 4) {
        data->assign(tiff + e + 8, tiff + e + 8 + bytes);
      } else {
        const uint32_t off = TestGet32(tiff, e + 8, le);
        if ((size_t)off + bytes > size) return false;
        data->assign(tiff + off, tiff + off + bytes);
      }
      if (type) *type = t;
      if (count) *count = c;
      return true;
    }
    return false;
  }

  uint32_t Pointer(uint32_t ifd_off, uint16_t tag) const {
    uint16_t type = 0;
    uint32_t count = 0;
    std::vector<uint8_t> data;
    if (!Find(ifd_off, tag, &type, &count, &data) || data.size() != 4)
      return 0;
    return TestGet32(data.data(), 0, le);
  }

  uint32_t NextIfd(uint32_t ifd_off) const {
    if (ifd_off + 2 > size) return 0;
    const uint32_t n = TestGet16(tiff, ifd_off, le);
    const size_t pos = ifd_off + 2 + (size_t)n * 12;
    if (pos + 4 > size) return 0;
    return TestGet32(tiff, pos, le);
  }
};

bool WriteSparseIfdAt(const std::wstring& path, uint64_t ifd_off, bool le) {
  std::vector<uint8_t> header(8, 0);
  header[0] = le ? 'I' : 'M';
  header[1] = le ? 'I' : 'M';
  TestPut16(&header, 2, 42, le);
  TestPut32(&header, 4, (uint32_t)ifd_off, le);
  const std::string make = "NIKON";
  std::vector<uint8_t> ascii = TestAscii(make);
  const uint32_t entry_count = 1;
  const uint64_t table_off = ifd_off;
  const uint64_t data_off = ifd_off + 2 + 12 + 4;
  std::vector<uint8_t> table(2 + 12 + 4, 0);
  TestPut16(&table, 0, (uint16_t)entry_count, le);
  TestPut16(&table, 2, 271, le);
  TestPut16(&table, 4, 2, le);
  TestPut32(&table, 6, (uint32_t)ascii.size(), le);
  TestPut32(&table, 10, (uint32_t)data_off, le);
  TestPut32(&table, 14, 0, le);

  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  auto write_at = [&](uint64_t off, const std::vector<uint8_t>& bytes) {
    LARGE_INTEGER pos;
    pos.QuadPart = (LONGLONG)off;
    if (!SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) return false;
    DWORD written = 0;
    return WriteFile(h, bytes.data(), (DWORD)bytes.size(), &written, nullptr) &&
           written == bytes.size();
  };
  bool ok = write_at(0, header) && write_at(table_off, table) &&
            write_at(data_off, ascii);
  CloseHandle(h);
  return ok;
}

void TestXmpHelpers() {
  using namespace pl;
  const std::string head =
      "<?xpacket begin=\"\xEF\xBB\xBF\" "
      "id=\"W5M0MpCehiHzreSzNTczkc9d\"?><x:xmpmeta><rdf:RDF/>"
      "</x:xmpmeta>";
  const std::string tail = "<?xpacket end=\"w\"?>";
  std::string packet = head + std::string(40, ' ') + tail;
  std::vector<uint8_t> xmp(packet.begin(), packet.end());
  const size_t orig = xmp.size();
  const size_t limit = orig - 15;
  CHECK(FitXmpPacketByTrimmingPadding(&xmp, limit));
  CHECK(xmp.size() == limit);
  CHECK(std::string(xmp.begin(), xmp.end()) ==
        head + std::string(25, ' ') + tail);
  CHECK(FitXmpPacketByTrimmingPadding(&xmp, limit));
  CHECK(xmp.size() == limit);

  // No packet wrapper: leave the data unchanged.
  std::vector<uint8_t> raw = {'<', 'a', '/', '>', ' ', ' ', ' ', ' '};
  const std::vector<uint8_t> raw_orig = raw;
  CHECK(!FitXmpPacketByTrimmingPadding(&raw, 5));
  CHECK(raw == raw_orig);

  // Not enough padding to reach the requested size.
  std::string p2 = head + "  " + tail;
  std::vector<uint8_t> x2(p2.begin(), p2.end());
  const size_t n2 = x2.size();
  CHECK(!FitXmpPacketByTrimmingPadding(&x2, n2 - 5));
  CHECK(x2.size() == n2);

  auto app1 = [](const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> out = {0xFF, 0xE1};
    const size_t len = payload.size() + 2;
    out.push_back((uint8_t)(len >> 8));
    out.push_back((uint8_t)len);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
  };
  const std::string xns = "http://ns.adobe.com/xap/1.0/";
  const std::string extns = "http://ns.adobe.com/xmp/extension/";
  const std::string guid(32, 'A');
  const std::string main_xmp =
      "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF "
      "xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\" "
      "xmlns:xmpNote=\"http://ns.adobe.com/xmp/note/\">"
      "<rdf:Description rdf:about=\"\" xmpNote:HasExtendedXMP=\"" +
      guid + "\"/></rdf:RDF></x:xmpmeta>";
  std::vector<uint8_t> main_payload(xns.begin(), xns.end());
  main_payload.push_back(0);
  main_payload.insert(main_payload.end(), main_xmp.begin(), main_xmp.end());

  auto ext_payload = [&](const std::string& g, uint32_t full_len,
                         uint32_t offset, const std::string& chunk) {
    std::vector<uint8_t> p(extns.begin(), extns.end());
    p.push_back(0);
    p.insert(p.end(), g.begin(), g.end());
    p.push_back((uint8_t)(full_len >> 24));
    p.push_back((uint8_t)(full_len >> 16));
    p.push_back((uint8_t)(full_len >> 8));
    p.push_back((uint8_t)full_len);
    p.push_back((uint8_t)(offset >> 24));
    p.push_back((uint8_t)(offset >> 16));
    p.push_back((uint8_t)(offset >> 8));
    p.push_back((uint8_t)offset);
    p.insert(p.end(), chunk.begin(), chunk.end());
    return p;
  };
  const std::string part1 = "<rdf:Description rdf:about=\"\">";
  const std::string part2 = "</rdf:Description>";
  const uint32_t full_len = (uint32_t)(part1.size() + part2.size());
  const std::vector<uint8_t> ext1 =
      ext_payload(guid, full_len, 0, part1);
  const std::vector<uint8_t> ext2 =
      ext_payload(guid, full_len, (uint32_t)part1.size(), part2);

  std::vector<uint8_t> jpeg = {0xFF, 0xD8};
  auto add = [&](const std::vector<uint8_t>& seg) {
    jpeg.insert(jpeg.end(), seg.begin(), seg.end());
  };
  add(app1(main_payload));
  add(app1(ext2));  // out of order on purpose: extraction sorts by offset
  add(app1(ext1));
  jpeg.insert(jpeg.end(), {0xFF, 0xD9});

  TempDir dir;
  const std::wstring path = dir.file(L"ext_xmp.jpg");
  CHECK(WriteBytes(path, jpeg));
  std::vector<uint8_t> out_exif, out_xmp;
  std::vector<std::string> warnings;
  std::vector<std::vector<uint8_t>> ext;
  ExtractMetadataFromJpegFile(path, &out_exif, &out_xmp, &warnings, &ext);
  CHECK(std::string(out_xmp.begin(), out_xmp.end()) == main_xmp);
  CHECK(ext.size() == 2);
  if (ext.size() == 2) {
    CHECK(ext[0] == ext1);
    CHECK(ext[1] == ext2);
  }
  CHECK(warnings.empty());

  // Main XMP without xmpNote:HasExtendedXMP: segments are not passed through.
  const std::string bad_main = "<x:xmpmeta/>";
  std::vector<uint8_t> bad_main_payload(xns.begin(), xns.end());
  bad_main_payload.push_back(0);
  bad_main_payload.insert(bad_main_payload.end(), bad_main.begin(),
                          bad_main.end());
  std::vector<uint8_t> jpeg_inconsistent = {0xFF, 0xD8};
  auto add_inc = [&](const std::vector<uint8_t>& seg) {
    jpeg_inconsistent.insert(jpeg_inconsistent.end(), seg.begin(), seg.end());
  };
  add_inc(app1(bad_main_payload));
  add_inc(app1(ext1));
  add_inc(app1(ext2));
  jpeg_inconsistent.insert(jpeg_inconsistent.end(), {0xFF, 0xD9});
  const std::wstring path_inc = dir.file(L"ext_inconsistent.jpg");
  CHECK(WriteBytes(path_inc, jpeg_inconsistent));
  std::vector<std::vector<uint8_t>> ext_inc = {{9, 9}};
  std::vector<std::string> w_inc;
  ExtractMetadataFromJpegFile(path_inc, &out_exif, &out_xmp, &w_inc,
                              &ext_inc);
  CHECK(std::string(out_xmp.begin(), out_xmp.end()) == bad_main);
  CHECK(ext_inc.empty());
  CHECK(w_inc.size() == 1);
  if (!w_inc.empty()) {
    CHECK(w_inc[0].find("Extended XMP is inconsistent") != std::string::npos);
  }

  // Without the extended output argument the old warning is preserved.
  std::vector<std::string> old_warnings;
  ExtractMetadataFromJpegFile(path, &out_exif, &out_xmp, &old_warnings,
                              nullptr);
  CHECK(old_warnings.size() == 1);
  if (!old_warnings.empty()) {
    CHECK(old_warnings[0].find("Extended XMP is not supported") !=
          std::string::npos);
  }

  // Extended segments without a main packet are not passed through.
  std::vector<uint8_t> jpeg2 = {0xFF, 0xD8};
  auto add2 = [&](const std::vector<uint8_t>& seg) {
    jpeg2.insert(jpeg2.end(), seg.begin(), seg.end());
  };
  add2(app1(ext1));
  jpeg2.insert(jpeg2.end(), {0xFF, 0xD9});
  const std::wstring path2 = dir.file(L"ext_only.jpg");
  CHECK(WriteBytes(path2, jpeg2));
  std::vector<std::vector<uint8_t>> ext_only = {{1, 2, 3}};
  std::vector<std::string> w2;
  ExtractMetadataFromJpegFile(path2, &out_exif, &out_xmp, &w2, &ext_only);
  CHECK(out_xmp.empty());
  CHECK(ext_only.empty());
  CHECK(!w2.empty());
}

void TestPngCompressedXmp() {
  using namespace pl;
  auto chunk = [](const char type[4], const std::vector<uint8_t>& data) {
    std::vector<uint8_t> out;
    const uint32_t n = (uint32_t)data.size();
    out.push_back((uint8_t)(n >> 24));
    out.push_back((uint8_t)(n >> 16));
    out.push_back((uint8_t)(n >> 8));
    out.push_back((uint8_t)n);
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    out.insert(out.end(), {0, 0, 0, 0});  // CRC is not checked by the parser
    return out;
  };
  auto make_png = [&](const std::vector<uint8_t>& compressed) {
    std::vector<uint8_t> itxt;
    const std::string kw = "XML:com.adobe.xmp";
    itxt.insert(itxt.end(), kw.begin(), kw.end());
    itxt.push_back(0);
    itxt.push_back(1);  // compressed
    itxt.push_back(0);  // zlib
    itxt.push_back(0);  // empty language tag
    itxt.push_back(0);  // empty translated keyword
    itxt.insert(itxt.end(), compressed.begin(), compressed.end());
    std::vector<uint8_t> png = {137, 80, 78, 71, 13, 10, 26, 10};
    const std::vector<uint8_t> ihdr(13, 0);
    auto h = chunk("IHDR", ihdr);
    auto t = chunk("iTXt", itxt);
    auto e = chunk("IEND", {});
    png.insert(png.end(), h.begin(), h.end());
    png.insert(png.end(), t.begin(), t.end());
    png.insert(png.end(), e.begin(), e.end());
    return png;
  };

  TempDir dir;
  // Fixed-Huffman zlib stream from zlib.compress(<x:xmpmeta .../>).
  const std::vector<uint8_t> fixed = {
      0x78, 0xDA, 0xB3, 0xA9, 0xB0, 0xAA, 0xC8, 0x2D, 0xC8, 0x4D, 0x2D, 0x49,
      0x54, 0xA8, 0xC8, 0xCD, 0xC9, 0x2B, 0xB6, 0xAA, 0xB0, 0x55, 0x4A, 0x4C,
      0xC9, 0x4F, 0x4A, 0xB5, 0x02, 0xB2, 0x41, 0xC2, 0xFA, 0x4A, 0x76, 0x36,
      0x45, 0x29, 0x69, 0x56, 0x41, 0x2E, 0x6E, 0xFA, 0x76, 0x36, 0xFA, 0x70,
      0xE5, 0x76, 0x00, 0x61, 0x93, 0x14, 0x26};
  const std::string expect_fixed =
      "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF/></x:xmpmeta>";
  const std::wstring p1 = dir.file(L"fixed.png");
  CHECK(WriteBytes(p1, make_png(fixed)));
  std::vector<uint8_t> exif, xmp;
  std::vector<std::string> warnings;
  ExtractMetadataFromPngFile(p1, &exif, &xmp, &warnings);
  CHECK(std::string(xmp.begin(), xmp.end()) == expect_fixed);
  CHECK(warnings.empty());

  // Stored (uncompressed DEFLATE block) zlib stream for "abcd".
  const std::vector<uint8_t> stored = {0x78, 0x01, 0x01, 0x04, 0x00,
                                       0xFB, 0xFF, 'a',  'b',  'c', 'd',
                                       0x03, 0xD8, 0x01, 0x8B};
  const std::wstring p2 = dir.file(L"stored.png");
  CHECK(WriteBytes(p2, make_png(stored)));
  xmp.clear();
  warnings.clear();
  ExtractMetadataFromPngFile(p2, &exif, &xmp, &warnings);
  CHECK(std::string(xmp.begin(), xmp.end()) == "abcd");
  CHECK(warnings.empty());

  // Corrupted compressed stream: warning, XMP skipped.
  std::vector<uint8_t> bad = fixed;
  bad[10] ^= 0xFF;
  const std::wstring p3 = dir.file(L"bad.png");
  CHECK(WriteBytes(p3, make_png(bad)));
  xmp.clear();
  warnings.clear();
  ExtractMetadataFromPngFile(p3, &exif, &xmp, &warnings);
  CHECK(xmp.empty());
  CHECK(warnings.size() == 1);
  if (!warnings.empty()) {
    CHECK(warnings[0].find("compressed PNG text XMP is corrupted") !=
          std::string::npos);
  }

  // Unsupported compression method -> warning, XMP skipped.
  const std::wstring p4 = dir.file(L"bad_method.png");
  std::vector<uint8_t> png = make_png(fixed);
  // iTXt chunk layout: signature(8) + IHDR chunk(12+13) + length(4) + "iTXt"
  // + keyword(17) + NUL + cflag + cmethod.
  const size_t cmethod_pos = 8 + 25 + 4 + 4 + 17 + 1 + 1;
  png[cmethod_pos] = 1;
  CHECK(WriteBytes(p4, png));
  xmp.clear();
  warnings.clear();
  ExtractMetadataFromPngFile(p4, &exif, &xmp, &warnings);
  CHECK(xmp.empty());
  CHECK(!warnings.empty());

  // tEXt and zTXt variants of XML:com.adobe.xmp.
  const std::string xmp_kw = "XML:com.adobe.xmp";
  auto make_text_png = [&](const char type[4], const std::vector<uint8_t>& body) {
    std::vector<uint8_t> payload(xmp_kw.begin(), xmp_kw.end());
    payload.push_back(0);
    payload.insert(payload.end(), body.begin(), body.end());
    std::vector<uint8_t> p = {137, 80, 78, 71, 13, 10, 26, 10};
    const std::vector<uint8_t> ihdr(13, 0);
    auto h = chunk("IHDR", ihdr);
    auto t = chunk(type, payload);
    auto e = chunk("IEND", {});
    p.insert(p.end(), h.begin(), h.end());
    p.insert(p.end(), t.begin(), t.end());
    p.insert(p.end(), e.begin(), e.end());
    return p;
  };
  const std::vector<uint8_t> plain_xmp(expect_fixed.begin(),
                                       expect_fixed.end());
  const std::wstring p5 = dir.file(L"text_xmp.png");
  CHECK(WriteBytes(p5, make_text_png("tEXt", plain_xmp)));
  xmp.clear();
  warnings.clear();
  ExtractMetadataFromPngFile(p5, &exif, &xmp, &warnings);
  CHECK(std::string(xmp.begin(), xmp.end()) == expect_fixed);
  CHECK(warnings.empty());

  std::vector<uint8_t> ztxt_body = {0};  // compression method 0 (zlib)
  ztxt_body.insert(ztxt_body.end(), fixed.begin(), fixed.end());
  const std::wstring p6 = dir.file(L"ztxt_xmp.png");
  CHECK(WriteBytes(p6, make_text_png("zTXt", ztxt_body)));
  xmp.clear();
  warnings.clear();
  ExtractMetadataFromPngFile(p6, &exif, &xmp, &warnings);
  CHECK(std::string(xmp.begin(), xmp.end()) == expect_fixed);
  CHECK(warnings.empty());

  // Fixed Huffman block followed by an empty stored block and another block:
  // verifies that byte-aligning for the stored block rewinds buffered bytes.
  const std::vector<uint8_t> mixed_zlib = {
      0x78, 0xDA, 0x72, 0x74, 0x1C, 0x05, 0xC4, 0x02, 0x00, 0x00, 0x00, 0x00,
      0xFF, 0xFF, 0x73, 0x1A, 0x05, 0x44, 0x03, 0x00, 0x90, 0x7F, 0x99, 0x85};
  std::vector<uint8_t> mixed_body = {0};
  mixed_body.insert(mixed_body.end(), mixed_zlib.begin(), mixed_zlib.end());
  const std::wstring p7 = dir.file(L"ztxt_mixed.png");
  CHECK(WriteBytes(p7, make_text_png("zTXt", mixed_body)));
  xmp.clear();
  warnings.clear();
  ExtractMetadataFromPngFile(p7, &exif, &xmp, &warnings);
  CHECK(std::string(xmp.begin(), xmp.end()) ==
        std::string(300, 'A') + std::string(300, 'B'));
  CHECK(warnings.empty());

  // eXIf larger than one JPEG APP1 segment is kept for formats that can
  // carry it (the JPEG front-end enforces its own 65,533-byte limit).
  std::vector<uint8_t> big_exif = {'I', 'I', 42, 0, 8, 0, 0, 0};
  big_exif.resize(70010, 0x5A);
  std::vector<uint8_t> p8 = {137, 80, 78, 71, 13, 10, 26, 10};
  const std::vector<uint8_t> ihdr8(13, 0);
  auto h8 = chunk("IHDR", ihdr8);
  auto e8 = chunk("eXIf", big_exif);
  auto i8 = chunk("IEND", {});
  p8.insert(p8.end(), h8.begin(), h8.end());
  p8.insert(p8.end(), e8.begin(), e8.end());
  p8.insert(p8.end(), i8.begin(), i8.end());
  const std::wstring path8 = dir.file(L"large_exif.png");
  CHECK(WriteBytes(path8, p8));
  exif.clear();
  xmp.clear();
  warnings.clear();
  ExtractMetadataFromPngFile(path8, &exif, &xmp, &warnings);
  CHECK(exif.size() == big_exif.size() + 6);
  CHECK(std::memcmp(exif.data(), "Exif\0\0", 6) == 0);
  CHECK(std::memcmp(exif.data() + 6, big_exif.data(), big_exif.size()) == 0);
  CHECK(warnings.empty());
}

void TestTiffExifExtraction() {
  using namespace pl;
  TempDir dir;
  const bool le = true;
  const std::vector<uint8_t> maker_note = {
      0x4E, 0x69, 0x6B, 0x6F, 0x6E, 0x00, 0x02, 0x00, 0x00, 0x00,
      0x49, 0x49, 0x2A, 0x00, 0x08, 0x00, 0x00, 0x00, 0xAB};
  const std::vector<uint8_t> unknown_value = {1, 2, 3, 4, 5, 6, 7};

  auto make_source = [&](bool little, bool with_thumbnail) {
    std::vector<TestTiffEntry> ifd0 = {
        TestAsciiEntry(271, "NIKON CORPORATION"),
        TestAsciiEntry(272, "NIKON Z 6_2"),
        TestEntry(274, 3, 1, TestBytes16(1, little)),
        TestEntry(282, 5, 1, TestRational(300, 1, little)),
        TestEntry(296, 3, 1, TestBytes16(2, little)),
        TestEntry(18246, 3, 1, TestBytes16(0, little)),  // RatingPercent
        TestEntry(18249, 3, 1, TestBytes16(5, little)),  // Rating
        TestEntry(65000, 7, (uint32_t)unknown_value.size(), unknown_value),
        TestEntry(256, 4, 1, TestBytes32(6048, little)),   // structural
        TestEntry(273, 4, 1, TestBytes32(999999, little)), // StripOffsets
        TestEntry(700, 1, 4, {'<', 'x', '>', 0}),          // XMP
    };
    std::vector<TestTiffEntry> exif = {
        TestEntry(37500, 7, (uint32_t)maker_note.size(), maker_note),
        TestAsciiEntry(42036, "NIKKOR Z 24-70mm f/4 S"),
        TestAsciiEntry(37510, "comment"),
        TestEntry(36864, 7, 4, {'0', '2', '3', '0'}),
    };
    std::vector<TestTiffEntry> gps = {
        TestAsciiEntry(1, "N"),
        TestAsciiEntry(18, "WGS-84"),
    };
    std::vector<TestTiffEntry> interop = {TestAsciiEntry(1, "R98")};
    return BuildSyntheticTiff(little, ifd0, exif, gps, interop,
                              with_thumbnail);
  };

  for (bool little : {true, false}) {
    const std::wstring path =
        dir.file(little ? L"rich_le.tif" : L"rich_be.tif");
    CHECK(WriteBytes(path, make_source(little, true)));
    std::vector<uint8_t> exif;
    std::vector<std::string> warnings;
    const TiffExifStatus st = ExtractExifFromTiffFile(
        path, kMaxJpegExifBytes, &exif, &warnings);
    CHECK(st == TiffExifStatus::kOk);
    CHECK(IsValidExifPayload(exif));
    CHECK(warnings.empty());
    ExifTestView v;
    CHECK(v.Init(exif));
    CHECK(v.le == little);
    CHECK(v.NextIfd(v.ifd0) == 0);
    std::vector<uint8_t> data;
    uint16_t type = 0;
    uint32_t count = 0;
    CHECK(v.Find(v.ifd0, 271, &type, &count, &data));
    CHECK(TestTrimmed(data) == "NIKON CORPORATION");
    CHECK(v.Find(v.ifd0, 18249, &type, &count, &data));
    CHECK(data == TestBytes16(5, little));
    CHECK(v.Find(v.ifd0, 65000, &type, &count, &data));
    CHECK(data == unknown_value);
    CHECK(v.Find(v.ifd0, 282, &type, &count, &data));
    CHECK(data == TestRational(300, 1, little));
    CHECK(!v.Find(v.ifd0, 256, &type, &count, &data));
    CHECK(!v.Find(v.ifd0, 273, &type, &count, &data));
    CHECK(!v.Find(v.ifd0, 700, &type, &count, &data));
    const uint32_t exif_off = v.Pointer(v.ifd0, 34665);
    CHECK(exif_off != 0);
    CHECK(v.Find(exif_off, 42036, &type, &count, &data));
    CHECK(TestTrimmed(data) == "NIKKOR Z 24-70mm f/4 S");
    CHECK(v.Find(exif_off, 37510, &type, &count, &data));
    CHECK(TestTrimmed(data) == "comment");
    CHECK(v.Find(exif_off, 37500, &type, &count, &data));
    CHECK(data == maker_note);
    const uint32_t gps_off = v.Pointer(v.ifd0, 34853);
    CHECK(gps_off != 0);
    CHECK(v.Find(gps_off, 18, &type, &count, &data));
    CHECK(TestTrimmed(data) == "WGS-84");
    const uint32_t interop_off = v.Pointer(exif_off, 40965);
    CHECK(interop_off != 0);
    CHECK(v.Find(interop_off, 1, &type, &count, &data));
    CHECK(TestTrimmed(data) == "R98");

    // Too small for the full payload: MakerNote is dropped first.
    std::vector<uint8_t> trimmed;
    std::vector<std::string> trim_warnings;
    const size_t limit = exif.size() - 1;
    const TiffExifStatus tst =
        ExtractExifFromTiffFile(path, limit, &trimmed, &trim_warnings);
    CHECK(tst == TiffExifStatus::kOk);
    CHECK(trimmed.size() <= limit);
    CHECK(IsValidExifPayload(trimmed));
    CHECK(!trim_warnings.empty());
    if (!trim_warnings.empty()) {
      CHECK(trim_warnings[0].find("MakerNote was omitted") !=
            std::string::npos);
    }
    ExifTestView tv;
    CHECK(tv.Init(trimmed));
    const uint32_t texif_off = tv.Pointer(tv.ifd0, 34665);
    CHECK(texif_off != 0);
    CHECK(!tv.Find(texif_off, 37500, &type, &count, &data));
    CHECK(tv.Find(texif_off, 42036, &type, &count, &data));

    // Tiny limit: everything is dropped and the result is kTooLarge.
    std::vector<uint8_t> tiny;
    std::vector<std::string> tiny_warnings;
    const TiffExifStatus too_small =
        ExtractExifFromTiffFile(path, 20, &tiny, &tiny_warnings);
    CHECK(too_small == TiffExifStatus::kTooLarge);
    CHECK(tiny.empty());
    CHECK(!tiny_warnings.empty());
  }

  // An ExifIFD containing only the Interop pointer must still be linked from
  // IFD0 after the ExifIFD pointer entries are rebuilt.
  {
    std::vector<TestTiffEntry> ifd0 = {TestAsciiEntry(271, "NIKON")};
    std::vector<TestTiffEntry> interop = {TestAsciiEntry(1, "R98")};
    const std::wstring path = dir.file(L"interop_only.tif");
    CHECK(WriteBytes(path,
                     BuildSyntheticTiff(true, ifd0, {}, {}, interop, false)));
    std::vector<uint8_t> exif;
    std::vector<std::string> warnings;
    CHECK(ExtractExifFromTiffFile(path, kMaxJpegExifBytes, &exif, &warnings) ==
          TiffExifStatus::kOk);
    ExifTestView v;
    CHECK(v.Init(exif));
    std::vector<uint8_t> data;
    CHECK(v.Find(v.ifd0, 34665, nullptr, nullptr, &data));
    const uint32_t exif_off = v.Pointer(v.ifd0, 34665);
    CHECK(exif_off != 0);
    const uint32_t interop_off = v.Pointer(exif_off, 40965);
    CHECK(interop_off != 0);
    CHECK(v.Find(interop_off, 1, nullptr, nullptr, &data));
    CHECK(TestTrimmed(data) == "R98");
  }

  // Unknown field types are skipped with a warning, other tags survive.
  {
    std::vector<TestTiffEntry> ifd0 = {
        TestEntry(65001, 99, 1, {0x11}),
        TestAsciiEntry(271, "NIKON"),
    };
    const std::wstring path = dir.file(L"unknown_type.tif");
    CHECK(WriteBytes(path,
                     BuildSyntheticTiff(le, ifd0, {}, {}, {}, false)));
    std::vector<uint8_t> exif;
    std::vector<std::string> warnings;
    CHECK(ExtractExifFromTiffFile(path, kMaxJpegExifBytes, &exif, &warnings) ==
          TiffExifStatus::kOk);
    CHECK(!warnings.empty());
    ExifTestView v;
    CHECK(v.Init(exif));
    std::vector<uint8_t> data;
    CHECK(v.Find(v.ifd0, 271, nullptr, nullptr, &data));
    CHECK(!v.Find(v.ifd0, 65001, nullptr, nullptr, &data));
  }

  // Structural-only TIFF: no EXIF metadata.
  {
    std::vector<TestTiffEntry> ifd0 = {
        TestEntry(256, 4, 1, TestBytes32(10, le)),
        TestEntry(257, 4, 1, TestBytes32(10, le)),
    };
    const std::wstring path = dir.file(L"no_exif.tif");
    CHECK(WriteBytes(path,
                     BuildSyntheticTiff(le, ifd0, {}, {}, {}, false)));
    std::vector<uint8_t> exif;
    CHECK(ExtractExifFromTiffFile(path, kMaxJpegExifBytes, &exif, nullptr) ==
          TiffExifStatus::kNone);
    CHECK(exif.empty());
  }

  // IFD0 beyond the 64 MiB prefix limit must still be reachable.
  {
    const std::wstring path = dir.file(L"sparse_large_offset.tif");
    const uint64_t ifd_off = 70ull << 20;
    CHECK(WriteSparseIfdAt(path, ifd_off, le));
    std::vector<uint8_t> exif;
    std::vector<std::string> warnings;
    CHECK(ExtractExifFromTiffFile(path, kMaxJpegExifBytes, &exif, &warnings) ==
          TiffExifStatus::kOk);
    ExifTestView v;
    CHECK(v.Init(exif));
    std::vector<uint8_t> data;
    CHECK(v.Find(v.ifd0, 271, nullptr, nullptr, &data));
    CHECK(TestTrimmed(data) == "NIKON");
  }

  // BigTIFF is reported as unsupported so callers can use the WIC fallback.
  {
    const std::wstring path = dir.file(L"big.tif");
    CHECK(WriteBytes(path, {'I', 'I', 43, 0, 8, 0, 0, 0, 0, 0, 0, 0}));
    std::vector<uint8_t> exif;
    CHECK(ExtractExifFromTiffFile(path, kMaxJpegExifBytes, &exif, nullptr) ==
          TiffExifStatus::kUnsupported);
  }

  // Malformed inputs do not crash and return a safe status.
  {
    std::vector<uint8_t> exif;
    CHECK(ExtractExifFromTiffFile(dir.file(L"missing.tif"),
                                  kMaxJpegExifBytes, &exif, nullptr) ==
          TiffExifStatus::kMalformed);
    const std::wstring empty = dir.file(L"empty.tif");
    CHECK(WriteBytes(empty, {}));
    CHECK(ExtractExifFromTiffFile(empty, kMaxJpegExifBytes, &exif, nullptr) ==
          TiffExifStatus::kMalformed);
    std::vector<uint8_t> bad_header = {'I', 'I', 42, 0, 0xFF, 0xFF, 0xFF,
                                       0xFF};
    const std::wstring bad = dir.file(L"bad_offset.tif");
    CHECK(WriteBytes(bad, bad_header));
    CHECK(ExtractExifFromTiffFile(bad, kMaxJpegExifBytes, &exif, nullptr) ==
          TiffExifStatus::kMalformed);
    std::vector<uint8_t> huge_count = {'I', 'I', 42, 0, 8, 0, 0, 0,
                                       0xFF, 0xFF};
    const std::wstring huge = dir.file(L"huge_count.tif");
    CHECK(WriteBytes(huge, huge_count));
    CHECK(ExtractExifFromTiffFile(huge, kMaxJpegExifBytes, &exif, nullptr) ==
          TiffExifStatus::kMalformed);
  }
}

void TestIptcHelpers() {
  using namespace pl;
  TempDir dir;
  const std::vector<uint8_t> iptc = {
      0x1C, 0x02, 0x05, 0x00, 0x05, 'H',  'e',  'l',  'l',
      'o',  0x1C, 0x02, 0x78, 0x00, 0x03, 'a',  'b',  'c'};

  std::vector<uint8_t> payload;
  CHECK(BuildIptcPhotoshopApp13Payload(iptc, &payload));
  CHECK(payload.size() > 14 && payload.size() <= kMaxApp13Payload);
  CHECK(std::memcmp(payload.data(), "Photoshop 3.0", 14) == 0);
  CHECK(std::memcmp(payload.data() + 14, "8BIM", 4) == 0);

  // Builder -> JPEG APP13 -> extractor round trip.
  auto app13 = [](const std::vector<uint8_t>& p) {
    std::vector<uint8_t> out = {0xFF, 0xED};
    const size_t len = p.size() + 2;
    out.push_back((uint8_t)(len >> 8));
    out.push_back((uint8_t)len);
    out.insert(out.end(), p.begin(), p.end());
    return out;
  };
  std::vector<uint8_t> jpeg = {0xFF, 0xD8};
  auto seg = app13(payload);
  jpeg.insert(jpeg.end(), seg.begin(), seg.end());
  jpeg.insert(jpeg.end(), {0xFF, 0xD9});
  const std::wstring jpg = dir.file(L"iptc.jpg");
  CHECK(WriteBytes(jpg, jpeg));
  std::vector<uint8_t> out;
  std::vector<std::string> warnings;
  CHECK(ExtractIptcFromJpegFile(jpg, &out, &warnings));
  CHECK(out == iptc);
  CHECK(warnings.empty());

  // Malformed Photoshop IRB is reported, not returned.
  std::vector<uint8_t> bad_payload = payload;
  bad_payload[14] = 'X';
  std::vector<uint8_t> bad_jpeg = {0xFF, 0xD8};
  auto bad_seg = app13(bad_payload);
  bad_jpeg.insert(bad_jpeg.end(), bad_seg.begin(), bad_seg.end());
  bad_jpeg.insert(bad_jpeg.end(), {0xFF, 0xD9});
  const std::wstring bad_jpg = dir.file(L"iptc_bad.jpg");
  CHECK(WriteBytes(bad_jpg, bad_jpeg));
  out.clear();
  warnings.clear();
  CHECK(!ExtractIptcFromJpegFile(bad_jpg, &out, &warnings));
  CHECK(out.empty());
  CHECK(!warnings.empty());
  if (!warnings.empty()) {
    CHECK(warnings[0].find("Photoshop IRB is malformed") != std::string::npos);
  }

  // PNG iTXt "Raw profile type iptc" (uncompressed and zlib-compressed).
  const std::vector<uint8_t> png_iptc = {
      0x1C, 0x02, 0x05, 0x00, 0x05, 'H',  'e',  'l',  'l',
      'o',  0x1C, 0x02, 0x78, 0x00, 0x03, 'a',  'b',  'c'};
  auto hexify = [](const std::vector<uint8_t>& d) {
    static const char kHex[] = "0123456789abcdef";
    std::string s;
    for (uint8_t b : d) {
      s.push_back(kHex[b >> 4]);
      s.push_back(kHex[b & 15]);
    }
    return s;
  };
  char len_line[32];
  std::snprintf(len_line, sizeof(len_line), "%8zu\n", png_iptc.size());
  std::string profile_text = std::string("\niptc\n") + len_line +
                             hexify(png_iptc) + "\n";
  auto png_chunk = [](const char type[4], const std::vector<uint8_t>& d) {
    std::vector<uint8_t> out;
    const uint32_t n = (uint32_t)d.size();
    out.push_back((uint8_t)(n >> 24));
    out.push_back((uint8_t)(n >> 16));
    out.push_back((uint8_t)(n >> 8));
    out.push_back((uint8_t)n);
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), d.begin(), d.end());
    out.insert(out.end(), {0, 0, 0, 0});
    return out;
  };
  auto make_png_itxt = [&](const std::vector<uint8_t>& payload,
                           uint8_t cflag) {
    std::vector<uint8_t> itxt;
    const std::string kw = "Raw profile type iptc";
    itxt.insert(itxt.end(), kw.begin(), kw.end());
    itxt.push_back(0);
    itxt.push_back(cflag);
    itxt.push_back(0);
    itxt.push_back(0);
    itxt.push_back(0);
    itxt.insert(itxt.end(), payload.begin(), payload.end());
    std::vector<uint8_t> png = {137, 80, 78, 71, 13, 10, 26, 10};
    const std::vector<uint8_t> ihdr(13, 0);
    auto h = png_chunk("IHDR", ihdr);
    auto t = png_chunk("iTXt", itxt);
    auto e = png_chunk("IEND", {});
    png.insert(png.end(), h.begin(), h.end());
    png.insert(png.end(), t.begin(), t.end());
    png.insert(png.end(), e.begin(), e.end());
    return png;
  };
  const std::vector<uint8_t> profile_bytes(profile_text.begin(),
                                           profile_text.end());
  const std::wstring p_png = dir.file(L"iptc_plain.png");
  CHECK(WriteBytes(p_png, make_png_itxt(profile_bytes, 0)));
  out.clear();
  warnings.clear();
  CHECK(ExtractIptcFromPngFile(p_png, &out, &warnings));
  CHECK(out == png_iptc);
  CHECK(warnings.empty());

  const std::vector<uint8_t> profile_zlib = {
      0x78, 0xDA, 0xE3, 0xCA, 0x2C, 0x28, 0x49, 0xE6, 0x52, 0x00, 0x03, 0x43,
      0x0B, 0x2E, 0xC3, 0x64, 0x03, 0x23, 0x03, 0x53, 0x03, 0x03, 0x03, 0x53,
      0x13, 0x0B, 0x33, 0x53, 0xB3, 0x64, 0x20, 0x4C, 0x03, 0x89, 0x99, 0x5B,
      0x00, 0xC5, 0x8C, 0xCD, 0x0C, 0xCD, 0x8C, 0xCC, 0x8C, 0xB9, 0x00, 0x2A,
      0xF3, 0x0B, 0x27};
  const std::wstring p_png_z = dir.file(L"iptc_comp.png");
  CHECK(WriteBytes(p_png_z, make_png_itxt(profile_zlib, 1)));
  out.clear();
  warnings.clear();
  CHECK(ExtractIptcFromPngFile(p_png_z, &out, &warnings));
  CHECK(out == png_iptc);
  CHECK(warnings.empty());

  auto make_png_text = [&](const char type[4], const std::vector<uint8_t>& body) {
    std::vector<uint8_t> payload;
    const std::string kw = "Raw profile type iptc";
    payload.insert(payload.end(), kw.begin(), kw.end());
    payload.push_back(0);
    payload.insert(payload.end(), body.begin(), body.end());
    std::vector<uint8_t> p = {137, 80, 78, 71, 13, 10, 26, 10};
    const std::vector<uint8_t> ihdr(13, 0);
    auto h = png_chunk("IHDR", ihdr);
    auto t = png_chunk(type, payload);
    auto e = png_chunk("IEND", {});
    p.insert(p.end(), h.begin(), h.end());
    p.insert(p.end(), t.begin(), t.end());
    p.insert(p.end(), e.begin(), e.end());
    return p;
  };
  const std::wstring p_png_text = dir.file(L"iptc_text.png");
  CHECK(WriteBytes(p_png_text, make_png_text("tEXt", profile_bytes)));
  out.clear();
  warnings.clear();
  CHECK(ExtractIptcFromPngFile(p_png_text, &out, &warnings));
  CHECK(out == png_iptc);
  CHECK(warnings.empty());

  std::vector<uint8_t> ztxt_iptc = {0};  // compression method 0 (zlib)
  ztxt_iptc.insert(ztxt_iptc.end(), profile_zlib.begin(), profile_zlib.end());
  const std::wstring p_png_ztxt = dir.file(L"iptc_ztxt.png");
  CHECK(WriteBytes(p_png_ztxt, make_png_text("zTXt", ztxt_iptc)));
  out.clear();
  warnings.clear();
  CHECK(ExtractIptcFromPngFile(p_png_ztxt, &out, &warnings));
  CHECK(out == png_iptc);
  CHECK(warnings.empty());

  const std::vector<uint8_t> bad_profile = {'b', 'a', 'd'};
  const std::wstring p_png_bad = dir.file(L"iptc_bad.png");
  CHECK(WriteBytes(p_png_bad, make_png_itxt(bad_profile, 0)));
  out.clear();
  warnings.clear();
  CHECK(!ExtractIptcFromPngFile(p_png_bad, &out, &warnings));
  CHECK(out.empty());
  CHECK(!warnings.empty());

  // TIFF tag 33723 as UNDEFINED, raw LONG bytes and byte-swapped LONGs.
  std::vector<uint8_t> padded = iptc;
  while (padded.size() % 4 != 0) padded.push_back(0);
  std::vector<uint8_t> swapped = padded;
  for (size_t i = 0; i < swapped.size(); i += 4) {
    std::swap(swapped[i], swapped[i + 3]);
    std::swap(swapped[i + 1], swapped[i + 2]);
  }
  auto make_tiff = [&](std::vector<TestTiffEntry> ifd0, bool little) {
    return BuildSyntheticTiff(little, std::move(ifd0), {}, {}, {}, false);
  };
  const std::wstring t1 = dir.file(L"iptc33723_undef.tif");
  CHECK(WriteBytes(t1, make_tiff(
                           {TestEntry(33723, 7, (uint32_t)iptc.size(), iptc)},
                           true)));
  out.clear();
  warnings.clear();
  CHECK(ExtractIptcFromTiffFile(t1, &out, &warnings));
  CHECK(out == iptc);
  CHECK(warnings.empty());

  const std::wstring t2 = dir.file(L"iptc33723_long.tif");
  CHECK(WriteBytes(t2, make_tiff(
                           {TestEntry(33723, 4, (uint32_t)(padded.size() / 4),
                                      padded)},
                           false)));
  out.clear();
  CHECK(ExtractIptcFromTiffFile(t2, &out, nullptr));
  CHECK(out == padded);

  const std::wstring t3 = dir.file(L"iptc33723_long_swapped.tif");
  CHECK(WriteBytes(t3, make_tiff(
                           {TestEntry(33723, 4, (uint32_t)(padded.size() / 4),
                                      swapped)},
                           true)));
  out.clear();
  CHECK(ExtractIptcFromTiffFile(t3, &out, nullptr));
  CHECK(out == padded);

  // TIFF Photoshop image resources (tag 34377).
  std::vector<uint8_t> irb(payload.begin() + 14, payload.end());
  const std::wstring t4 = dir.file(L"iptc34377.tif");
  CHECK(WriteBytes(t4, make_tiff(
                           {TestEntry(34377, 7, (uint32_t)irb.size(), irb)},
                           true)));
  out.clear();
  CHECK(ExtractIptcFromTiffFile(t4, &out, nullptr));
  CHECK(out == iptc);

  // Too large for one APP13 segment.
  std::vector<uint8_t> huge(kMaxApp13Payload, 0x41);
  std::vector<uint8_t> huge_payload;
  CHECK(!BuildIptcPhotoshopApp13Payload(huge, &huge_payload));
  CHECK(huge_payload.empty());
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

void TestThreadSafeOutput() {
  TempDir dir;
  std::vector<wchar_t> old_env(32768, L'\0');
  const DWORD old_len = GetEnvironmentVariableW(
      L"LOCALAPPDATA", old_env.data(), (DWORD)old_env.size());
  const bool old_too_long = old_len >= old_env.size();
  const bool had_old = old_len > 0 && !old_too_long;
  if (!old_too_long) {
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA", dir.path().c_str()));
  }

  constexpr int kThreads = 4;
  constexpr int kMessages = 80;
  std::vector<std::wstring> expected;
  expected.reserve((size_t)kThreads * kMessages);
  for (int t = 0; t < kThreads; ++t) {
    for (int i = 0; i < kMessages; ++i) {
      std::wstring msg = L"thread-" + std::to_wstring(t) + L" message-" +
                         std::to_wstring(i) + L" ";
      msg.append(120, L'x');
      expected.push_back(std::move(msg));
    }
  }
  {
    pl::Output out;
    out.Init(L"plcommon-output-test", true);
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
      threads.emplace_back([&, t] {
        for (int i = 0; i < kMessages; ++i) {
          out.Info(expected[(size_t)t * kMessages + i]);
        }
      });
    }
    for (auto& thread : threads) thread.join();
    out.Close();
  }

  if (!old_too_long) {
    if (had_old) {
      CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA", old_env.data()));
    } else {
      CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA", nullptr));
    }
  }

  bool ok = false;
  const std::wstring log = pl::ReadTextFile(
      (dir.path() / L"plcommon-output-test" / L"plcommon-output-test.log")
          .wstring(),
      &ok);
  CHECK(ok);
  std::vector<bool> seen(expected.size(), false);
  size_t matched = 0;
  size_t pos = 0;
  while (pos <= log.size()) {
    size_t end = log.find(L'\n', pos);
    if (end == std::wstring::npos) end = log.size();
    std::wstring line = log.substr(pos, end - pos);
    if (!line.empty() && line.back() == L'\r') line.pop_back();
    const size_t marker = line.find(L"INFO  thread-");
    if (marker != std::wstring::npos) {
      const std::wstring payload = line.substr(marker + 6);
      bool found = false;
      for (size_t i = 0; i < expected.size(); ++i) {
        if (payload == expected[i]) {
          CHECK(!seen[i]);
          seen[i] = true;
          ++matched;
          found = true;
          break;
        }
      }
      CHECK(found);
    }
    if (end == log.size()) break;
    pos = end + 1;
  }
  CHECK(matched == expected.size());
}

void TestThreadSafeReservations() {
  TempDir dir;
  std::vector<std::wstring> inputs;
  for (int i = 0; i < 8; ++i) {
    const std::wstring path = dir.file(L"input-" + std::to_wstring(i) + L".tif");
    CHECK(WriteBytes(path, {1}));
    inputs.push_back(path);
  }
  pl::OutputReservations reserved(inputs);
  constexpr int kThreads = 4;
  constexpr int kPerThread = 50;
  std::atomic<bool> ok{true};
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&, t] {
      for (int i = 0; i < kPerThread; ++i) {
        const std::wstring path = dir.file(
            L"out-" + std::to_wstring(t) + L"-" + std::to_wstring(i) +
            L".bin");
        if (reserved.Contains(path)) ok.store(false);
        reserved.Add(path);
        if (!reserved.Contains(path)) ok.store(false);
      }
    });
  }
  for (auto& thread : threads) thread.join();
  CHECK(ok.load());
  CHECK(reserved.size() == inputs.size() + (size_t)kThreads * kPerThread);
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
  TestXmpHelpers();
  TestPngCompressedXmp();
  TestTiffExifExtraction();
  TestIptcHelpers();
  TestBatchReservations();
  TestThreadSafeOutput();
  TestThreadSafeReservations();
  TestWicHelpers();
  if (g_failures != 0) {
    std::fprintf(stderr, "%d check(s) failed\n", g_failures);
    return 1;
  }
  std::printf("all plcommon tests passed\n");
  return 0;
}
