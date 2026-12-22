// Shared helpers for pljpegli (PhotoLab + jpegli wrapper).
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace pl {

struct DecodedImage {
  uint32_t width = 0;
  uint32_t height = 0;
  bool is_16bit = false;
  int channels = 3;  // 3 = RGB, 1 = grayscale
  std::vector<uint8_t> pixels;  // tightly packed rows, native endian
  std::vector<uint8_t> icc;     // raw ICC profile bytes (may be empty)
  std::vector<uint8_t> exif;    // APP1 payload including "Exif\0\0" (may be empty)
  std::wstring format;          // human readable, e.g. "TIFF 16-bit RGB"
};

struct EncodeOptions {
  bool use_quality = false;  // true: use `quality`, false: use `distance`
  int quality = 90;
  float distance = 1.0f;
  std::string chroma = "444";  // 444 | 440 | 422 | 420
  int progressive = 2;         // 0..2
  bool adaptive_quant = true;
  bool keep_exif = true;
  bool keep_icc = true;
};

std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);
std::wstring Trim(const std::wstring& s);
std::wstring ToLower(const std::wstring& s);
bool StartsWithNoCase(const std::wstring& s, const std::wstring& prefix);
bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix);
bool ParseBool(const std::wstring& s, bool* out);
bool ReadWholeFile(const std::wstring& path, std::vector<uint8_t>* data,
                   size_t max_size);

}  // namespace pl
