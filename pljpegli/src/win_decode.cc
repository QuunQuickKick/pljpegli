// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include "win_decode.h"

#include <propvarutil.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <new>

#include "pl/exif.h"

using Microsoft::WRL::ComPtr;

namespace pl {
namespace {

enum class Container { kUnknown, kJpeg, kPng, kTiff, kBmp, kGif };

Container DetectContainer(const std::wstring& path) {
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return Container::kUnknown;
  uint8_t b[16] = {};
  DWORD got = 0;
  ReadFile(h, b, sizeof(b), &got, nullptr);
  CloseHandle(h);
  if (got >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF)
    return Container::kJpeg;
  static const uint8_t kPng[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  if (got >= 8 && memcmp(b, kPng, 8) == 0) return Container::kPng;
  if (got >= 4 && ((b[0] == 'I' && b[1] == 'I' && b[2] == 42 && b[3] == 0) ||
                   (b[0] == 'M' && b[1] == 'M' && b[2] == 0 && b[3] == 42)))
    return Container::kTiff;
  if (got >= 2 && b[0] == 'B' && b[1] == 'M') return Container::kBmp;
  if (got >= 6 && (memcmp(b, "GIF87a", 6) == 0 || memcmp(b, "GIF89a", 6) == 0))
    return Container::kGif;
  return Container::kUnknown;
}

const wchar_t* ContainerName(Container c) {
  switch (c) {
    case Container::kJpeg:
      return L"JPEG";
    case Container::kPng:
      return L"PNG";
    case Container::kTiff:
      return L"TIFF";
    case Container::kBmp:
      return L"BMP";
    case Container::kGif:
      return L"GIF";
    default:
      return L"image";
  }
}

bool IsGrayFormat(const WICPixelFormatGUID& g) {
  return g == GUID_WICPixelFormat8bppGray ||
         g == GUID_WICPixelFormat16bppGray ||
         g == GUID_WICPixelFormat16bppGrayFixedPoint ||
         g == GUID_WICPixelFormat16bppGrayHalf ||
         g == GUID_WICPixelFormat32bppGrayFloat ||
         g == GUID_WICPixelFormat32bppGrayFixedPoint;
}

bool IsDeepFormat(const WICPixelFormatGUID& g) {
  return g == GUID_WICPixelFormat16bppGray ||
         g == GUID_WICPixelFormat16bppGrayFixedPoint ||
         g == GUID_WICPixelFormat16bppGrayHalf ||
         g == GUID_WICPixelFormat32bppGrayFloat ||
         g == GUID_WICPixelFormat32bppGrayFixedPoint ||
         g == GUID_WICPixelFormat48bppRGB ||
         g == GUID_WICPixelFormat48bppRGBFixedPoint ||
         g == GUID_WICPixelFormat48bppRGBHalf ||
         g == GUID_WICPixelFormat64bppRGB ||
         g == GUID_WICPixelFormat64bppRGBA ||
         g == GUID_WICPixelFormat64bppPRGBA ||
         g == GUID_WICPixelFormat64bppRGBAFixedPoint ||
         g == GUID_WICPixelFormat64bppRGBAHalf ||
         g == GUID_WICPixelFormat64bppRGBFixedPoint ||
         g == GUID_WICPixelFormat64bppRGBHalf ||
         g == GUID_WICPixelFormat128bppRGBAFloat ||
         g == GUID_WICPixelFormat128bppRGBFloat ||
         g == GUID_WICPixelFormat128bppPRGBAFloat ||
         g == GUID_WICPixelFormat128bppRGBAFixedPoint ||
         g == GUID_WICPixelFormat128bppRGBFixedPoint;
}

std::wstring FormatHr(const wchar_t* what, HRESULT hr) {
  wchar_t buf[128];
  swprintf(buf, 128, L"%ls failed (HRESULT 0x%08lX)", what,
           (unsigned long)hr);
  return buf;
}

bool ExtractIcc(IWICImagingFactory* factory, IWICBitmapFrameDecode* frame,
                std::vector<uint8_t>* icc) {
  UINT count = 0;
  if (FAILED(frame->GetColorContexts(0, nullptr, &count)) || count == 0 ||
      count > 64)
    return false;
  std::vector<ComPtr<IWICColorContext>> ctx(count);
  std::vector<IWICColorContext*> raw(count, nullptr);
  for (UINT i = 0; i < count; ++i) {
    if (FAILED(factory->CreateColorContext(&ctx[i]))) return false;
    raw[i] = ctx[i].Get();
  }
  UINT got = 0;
  if (FAILED(frame->GetColorContexts(count, raw.data(), &got)) || got > count)
    return false;
  for (UINT i = 0; i < got; ++i) {
    WICColorContextType type = WICColorContextUninitialized;
    if (FAILED(ctx[i]->GetType(&type)) || type != WICColorContextProfile)
      continue;
    UINT cb = 0;
    if (FAILED(ctx[i]->GetProfileBytes(0, nullptr, &cb)) || cb < 128 ||
        cb > kMaxIccBytes)
      continue;
    std::vector<uint8_t> bytes(cb);
    UINT written = 0;
    if (SUCCEEDED(ctx[i]->GetProfileBytes(cb, bytes.data(), &written)) &&
        written >= 128 && written <= cb) {
      bytes.resize(written);
      // Basic ICC header sanity check: profile signature at offset 36.
      if (memcmp(bytes.data() + 36, "acsp", 4) != 0) continue;
      *icc = std::move(bytes);
      return true;
    }
  }
  return false;
}

bool PropToBlob(const PROPVARIANT& v, std::vector<uint8_t>* out) {
  if (v.vt == VT_BLOB) {
    if (!v.blob.pBlobData || v.blob.cbSize == 0 ||
        v.blob.cbSize > kMaxIccBytes)
      return false;
    out->assign(v.blob.pBlobData, v.blob.pBlobData + v.blob.cbSize);
    return true;
  }
  if (v.vt == (VT_VECTOR | VT_UI1)) {
    if (!v.caub.pElems || v.caub.cElems == 0 || v.caub.cElems > kMaxIccBytes)
      return false;
    out->assign(v.caub.pElems, v.caub.pElems + v.caub.cElems);
    return true;
  }
  return false;
}

bool ReadBlobMetadata(IWICMetadataQueryReader* reader, LPCWSTR name,
                      std::vector<uint8_t>* out) {
  if (!reader) return false;
  PROPVARIANT v;
  PropVariantInit(&v);
  bool ok = false;
  if (SUCCEEDED(reader->GetMetadataByName(name, &v))) ok = PropToBlob(v, out);
  PropVariantClear(&v);
  return ok;
}

}  // namespace

bool DecodeImageWithWic(IWICImagingFactory* factory, const std::wstring& path,
                        DecodedImage* out, std::wstring* err,
                        std::vector<std::string>* warnings) {
  *out = DecodedImage();
  Container container = DetectContainer(path);
  if (container == Container::kUnknown) {
    *err = L"unsupported or unrecognized file format (supported: TIFF, PNG, "
           L"JPEG, BMP, GIF)";
    return false;
  }

  ComPtr<IWICBitmapDecoder> decoder;
  // OnDemand lets us decode the pixels even when a file carries malformed
  // metadata (EXIF/ICC); metadata is then read best-effort below.
  HRESULT hr = factory->CreateDecoderFromFilename(
      path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
      &decoder);
  if (FAILED(hr)) {
    *err = FormatHr(L"WIC decoder creation", hr);
    return false;
  }
  ComPtr<IWICBitmapFrameDecode> frame;
  hr = decoder->GetFrame(0, &frame);
  if (FAILED(hr)) {
    *err = FormatHr(L"WIC GetFrame", hr);
    return false;
  }
  UINT w = 0, h = 0;
  hr = frame->GetSize(&w, &h);
  if (FAILED(hr) || w == 0 || h == 0) {
    *err = L"image has invalid dimensions";
    return false;
  }
  if (w > 65535 || h > 65535) {
    *err = L"image dimensions exceed the JPEG limit of 65535 pixels";
    return false;
  }
  WICPixelFormatGUID native = {};
  hr = frame->GetPixelFormat(&native);
  if (FAILED(hr)) {
    *err = FormatHr(L"WIC GetPixelFormat", hr);
    return false;
  }
  const bool gray = IsGrayFormat(native);
  const bool deep = IsDeepFormat(native);

  WICPixelFormatGUID target;
  if (gray) {
    target = deep ? GUID_WICPixelFormat16bppGray : GUID_WICPixelFormat8bppGray;
  } else {
    target = deep ? GUID_WICPixelFormat48bppRGB : GUID_WICPixelFormat24bppRGB;
  }
  const int channels = gray ? 1 : 3;
  const uint32_t bytes_per_sample = deep ? 2 : 1;
  const uint32_t bytes_per_pixel = (uint32_t)channels * bytes_per_sample;

  ComPtr<IWICFormatConverter> converter;
  hr = factory->CreateFormatConverter(&converter);
  if (FAILED(hr)) {
    *err = FormatHr(L"WIC format converter", hr);
    return false;
  }
  hr = converter->Initialize(frame.Get(), target, WICBitmapDitherTypeNone,
                             nullptr, 0.0, WICBitmapPaletteTypeCustom);
  if (FAILED(hr)) {
    *err = FormatHr(L"pixel format conversion", hr);
    return false;
  }

  const uint64_t stride64 = (uint64_t)w * bytes_per_pixel;
  const uint64_t total64 = stride64 * h;
  // Keep the buffer well inside the 32-bit CopyPixels size parameter and
  // avoid trying to allocate multi-gigabyte pixel buffers.
  constexpr uint64_t kMaxDecodedBytes = 2ull << 30;
  if (total64 == 0 || total64 > kMaxDecodedBytes ||
      total64 > (uint64_t)0xFFFFFFFFull || stride64 > (uint64_t)0xFFFFFFFFull) {
    *err = L"image is too large to decode";
    return false;
  }
  const UINT stride = (UINT)stride64;
  try {
    out->pixels.resize((size_t)total64);
  } catch (const std::bad_alloc&) {
    *err = L"not enough memory to decode the image";
    return false;
  }
  hr = converter->CopyPixels(nullptr, stride, (UINT)total64, out->pixels.data());
  if (FAILED(hr)) {
    out->pixels.clear();
    *err = FormatHr(L"pixel decoding", hr);
    return false;
  }
  out->width = w;
  out->height = h;
  out->is_16bit = deep;
  out->channels = channels;

  wchar_t fmt[64];
  swprintf(fmt, 64, L"%ls %ls-bit %ls", ContainerName(container),
           deep ? L"16" : L"8", gray ? L"gray" : L"RGB");
  out->format = fmt;

  // ICC profile.
  ExtractIcc(factory, frame.Get(), &out->icc);
  if (out->icc.empty()) {
    ComPtr<IWICMetadataQueryReader> reader;
    if (SUCCEEDED(frame->GetMetadataQueryReader(&reader)) && reader) {
      if (container == Container::kPng) {
        ReadBlobMetadata(reader.Get(), L"/iCCP/ProfileData", &out->icc);
      } else if (container == Container::kTiff) {
        ReadBlobMetadata(reader.Get(), L"/ifd/{ushort=34675}", &out->icc);
      }
    }
  }

  // EXIF (stored as a complete APP1 payload starting with "Exif\0\0") and XMP
  // (raw XMP packet bytes). BMP and GIF carry no EXIF/XMP metadata.
  if (container == Container::kJpeg) {
    ExtractMetadataFromJpegFile(path, &out->exif, &out->xmp, warnings);
  } else if (container == Container::kPng) {
    ExtractMetadataFromPngFile(path, &out->exif, &out->xmp, warnings);
  } else if (container == Container::kTiff) {
    ComPtr<IWICMetadataQueryReader> reader;
    bool reader_ok = false;
    if (SUCCEEDED(frame->GetMetadataQueryReader(&reader)) && reader) {
      reader_ok = true;
      BuildExifFromWic(reader.Get(), &out->exif);
    }
    XmpStatus st = XmpStatus::kNone;
    if (reader_ok) {
      st = ExtractXmpFromTiffWic(reader.Get(), &out->xmp);
    }
    if (st == XmpStatus::kNone) {
      // WIC did not expose the XMP tag (or metadata could not be read at
      // all): fall back to reading tag 700 directly from classic TIFF.
      st = ExtractXmpFromTiffFile(path, &out->xmp);
    }
    if (st == XmpStatus::kTooLarge && warnings) {
      warnings->push_back("XMP data is too large; XMP was skipped");
    }
  }
  return true;
}

}  // namespace pl
