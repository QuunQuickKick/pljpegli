// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// EXIF extraction (JPEG APP1 / PNG eXIf) and TIFF -> EXIF APP1 rebuilding
// from WIC metadata.
#include "pl/exif.h"

#include <propvarutil.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <cwctype>

#include "inflate.h"
#include "metadata_reader.h"
#include "pl/file_io.h"

using Microsoft::WRL::ComPtr;

namespace pl {
namespace {

constexpr uint16_t kTypeByte = 1;
constexpr uint16_t kTypeAscii = 2;
constexpr uint16_t kTypeShort = 3;
constexpr uint16_t kTypeLong = 4;
constexpr uint16_t kTypeRational = 5;
constexpr uint16_t kTypeUndefined = 7;
constexpr uint16_t kTypeSlong = 9;
constexpr uint16_t kTypeSrational = 10;

// Maximum bytes of a single EXIF entry. The whole APP1 payload is limited to
// 65533 bytes, so no useful single entry can be larger than this. Bounding it
// early prevents a malicious TIFF from making us allocate huge buffers.
constexpr size_t kMaxEntryBytes = 60000;
// JPEG/PNG headers (EXIF/ICC/XMP) are scanned from at most this many bytes.
constexpr size_t kMetadataReadLimit = 64ull << 20;

uint32_t TypeSize(uint16_t type) {
  switch (type) {
    case 1:
    case 2:
    case 6:
    case 7:
      return 1;
    case 3:
    case 8:
      return 2;
    case 4:
    case 9:
    case 11:
      return 4;
    case 5:
    case 10:
    case 12:
      return 8;
    default:
      return 0;
  }
}

void Put16(std::vector<uint8_t>* d, uint16_t v) {
  d->push_back((uint8_t)(v & 0xFF));
  d->push_back((uint8_t)(v >> 8));
}
void Put32(std::vector<uint8_t>* d, uint32_t v) {
  d->push_back((uint8_t)(v & 0xFF));
  d->push_back((uint8_t)((v >> 8) & 0xFF));
  d->push_back((uint8_t)((v >> 16) & 0xFF));
  d->push_back((uint8_t)((v >> 24) & 0xFF));
}

struct TagDef {
  uint16_t tag;
  uint16_t type;
};

const TagDef kIfd0Tags[] = {
    {271, kTypeAscii},      {272, kTypeAscii},     {274, kTypeShort},
    {282, kTypeRational},   {283, kTypeRational},  {296, kTypeShort},
    {305, kTypeAscii},      {306, kTypeAscii},     {315, kTypeAscii},
    {318, kTypeRational},   {319, kTypeRational},  {529, kTypeRational},
    {531, kTypeShort},      {532, kTypeRational},  {33432, kTypeAscii},
};

const TagDef kExifTags[] = {
    {33434, kTypeRational},   {33437, kTypeRational},   {34850, kTypeShort},
    {34852, kTypeAscii},      {34855, kTypeShort},      {34856, kTypeUndefined},
    {34864, kTypeShort},      {34866, kTypeLong},       {36864, kTypeUndefined},
    {36867, kTypeAscii},      {36868, kTypeAscii},      {36880, kTypeAscii},
    {36881, kTypeAscii},      {36882, kTypeAscii},      {37121, kTypeUndefined},
    {37122, kTypeRational},   {37377, kTypeSrational},  {37378, kTypeRational},
    {37379, kTypeSrational},  {37380, kTypeSrational},  {37381, kTypeRational},
    {37382, kTypeRational},   {37383, kTypeShort},      {37384, kTypeShort},
    {37385, kTypeShort},      {37386, kTypeRational},   {37396, kTypeShort},
    {37500, kTypeUndefined},  {37510, kTypeUndefined},  {37520, kTypeAscii},
    {37521, kTypeAscii},      {37522, kTypeAscii},      {40960, kTypeUndefined},
    {40961, kTypeShort},      {40962, kTypeLong},       {40963, kTypeLong},
    {40964, kTypeAscii},      {41483, kTypeRational},   {41484, kTypeUndefined},
    {41486, kTypeRational},   {41487, kTypeRational},   {41488, kTypeShort},
    {41492, kTypeShort},      {41493, kTypeRational},   {41495, kTypeShort},
    {41728, kTypeUndefined},  {41729, kTypeUndefined},  {41730, kTypeUndefined},
    {41985, kTypeShort},      {41986, kTypeShort},      {41987, kTypeShort},
    {41988, kTypeRational},   {41989, kTypeShort},      {41990, kTypeShort},
    {41991, kTypeShort},      {41992, kTypeShort},      {41993, kTypeShort},
    {41994, kTypeShort},      {41995, kTypeUndefined},  {41996, kTypeShort},
    {42016, kTypeAscii},      {42032, kTypeAscii},      {42033, kTypeAscii},
    {42034, kTypeRational},   {42035, kTypeAscii},      {42036, kTypeAscii},
    {42037, kTypeAscii},      {42240, kTypeRational},
};

const TagDef kGpsTags[] = {
    {0, kTypeByte},      {1, kTypeAscii},     {2, kTypeRational},
    {3, kTypeAscii},     {4, kTypeRational},  {5, kTypeByte},
    {6, kTypeRational},  {7, kTypeRational},  {8, kTypeAscii},
    {9, kTypeAscii},     {10, kTypeAscii},    {11, kTypeRational},
    {12, kTypeAscii},    {13, kTypeRational}, {14, kTypeRational},
    {15, kTypeRational}, {16, kTypeAscii},    {17, kTypeRational},
    {18, kTypeAscii},    {19, kTypeAscii},    {20, kTypeRational},
    {21, kTypeRational}, {22, kTypeRational}, {23, kTypeRational},
    {24, kTypeRational}, {25, kTypeRational}, {26, kTypeRational},
    {27, kTypeUndefined}, {28, kTypeUndefined}, {29, kTypeAscii},
    {30, kTypeShort},    {31, kTypeRational},
};

const TagDef kInteropTags[] = {
    {1, kTypeAscii},
    {2, kTypeUndefined},
    {4096, kTypeAscii},
    {4097, kTypeUndefined},
    {4098, kTypeRational},
};

const TagDef* FindTag(const TagDef* defs, size_t n, uint16_t tag) {
  for (size_t i = 0; i < n; ++i) {
    if (defs[i].tag == tag) return &defs[i];
  }
  return nullptr;
}

// WIC packs RATIONAL as (denominator << 32) | numerator.
void AppendRational(std::vector<uint8_t>* d, uint64_t raw) {
  Put32(d, (uint32_t)(raw & 0xFFFFFFFFull));
  Put32(d, (uint32_t)(raw >> 32));
}
void AppendSRational(std::vector<uint8_t>* d, uint64_t raw) {
  Put32(d, (uint32_t)(raw & 0xFFFFFFFFull));
  Put32(d, (uint32_t)((raw >> 32) & 0xFFFFFFFFull));
}

bool PropToAscii(const PROPVARIANT& v, std::vector<uint8_t>* data) {
  if (v.vt == VT_LPSTR && v.pszVal) {
    size_t n = strlen(v.pszVal);
    if (n > kMaxEntryBytes) return false;
    data->assign(v.pszVal, v.pszVal + n);
    data->push_back(0);
    return true;
  }
  if ((v.vt == VT_LPWSTR && v.pwszVal) || v.vt == VT_BSTR) {
    const wchar_t* w = (v.vt == VT_BSTR) ? v.bstrVal : v.pwszVal;
    if (!w) return false;
    int n = WideCharToMultiByte(CP_ACP, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0 || (size_t)n > kMaxEntryBytes) return false;
    data->resize((size_t)n);
    WideCharToMultiByte(CP_ACP, 0, w, -1, (char*)data->data(), n, nullptr,
                        nullptr);
    return true;
  }
  return false;
}

bool PropToBytes(const PROPVARIANT& v, std::vector<uint8_t>* data) {
  if (v.vt == VT_BLOB) {
    if (!v.blob.pBlobData || v.blob.cbSize == 0 ||
        v.blob.cbSize > kMaxEntryBytes)
      return false;
    data->assign(v.blob.pBlobData, v.blob.pBlobData + v.blob.cbSize);
    return true;
  }
  if (v.vt == (VT_VECTOR | VT_UI1) || v.vt == (VT_VECTOR | VT_I1)) {
    const ULONG count = v.caub.cElems;
    if (count == 0 || count > kMaxEntryBytes) return false;
    const uint8_t* p = (v.vt == (VT_VECTOR | VT_UI1))
                           ? v.caub.pElems
                           : (const uint8_t*)v.cac.pElems;
    if (!p) return false;
    data->assign(p, p + count);
    return true;
  }
  if (v.vt == VT_UI1) {
    data->assign(1, (uint8_t)v.bVal);
    return true;
  }
  return false;
}

bool PropToShorts(const PROPVARIANT& v, std::vector<uint8_t>* data) {
  if (v.vt == VT_UI2) {
    Put16(data, v.uiVal);
    return true;
  }
  if (v.vt == VT_I2) {
    Put16(data, (uint16_t)v.iVal);
    return true;
  }
  if (v.vt == VT_UI4 && v.ulVal <= 0xFFFF) {
    Put16(data, (uint16_t)v.ulVal);
    return true;
  }
  if (v.vt == (VT_VECTOR | VT_UI2)) {
    if (v.caui.cElems == 0 || v.caui.cElems > kMaxEntryBytes / 2 ||
        !v.caui.pElems)
      return false;
    for (ULONG i = 0; i < v.caui.cElems; ++i) Put16(data, v.caui.pElems[i]);
    return true;
  }
  if (v.vt == (VT_VECTOR | VT_I2)) {
    if (v.cai.cElems == 0 || v.cai.cElems > kMaxEntryBytes / 2 || !v.cai.pElems)
      return false;
    for (ULONG i = 0; i < v.cai.cElems; ++i)
      Put16(data, (uint16_t)v.cai.pElems[i]);
    return true;
  }
  return false;
}

bool PropToLongs(const PROPVARIANT& v, std::vector<uint8_t>* data,
                 bool is_signed) {
  if (v.vt == VT_UI4) {
    Put32(data, v.ulVal);
    return true;
  }
  if (v.vt == VT_I4) {
    Put32(data, (uint32_t)v.lVal);
    return true;
  }
  if (v.vt == VT_UI2) {
    Put32(data, v.uiVal);
    return true;
  }
  if (v.vt == (VT_VECTOR | VT_UI4)) {
    if (v.caul.cElems == 0 || v.caul.cElems > kMaxEntryBytes / 4 ||
        !v.caul.pElems)
      return false;
    for (ULONG i = 0; i < v.caul.cElems; ++i) Put32(data, v.caul.pElems[i]);
    return true;
  }
  if (v.vt == (VT_VECTOR | VT_I4)) {
    if (v.cal.cElems == 0 || v.cal.cElems > kMaxEntryBytes / 4 || !v.cal.pElems)
      return false;
    for (ULONG i = 0; i < v.cal.cElems; ++i)
      Put32(data, (uint32_t)v.cal.pElems[i]);
    return true;
  }
  (void)is_signed;
  return false;
}

bool PropToRationals(const PROPVARIANT& v, std::vector<uint8_t>* data,
                     bool is_signed) {
  auto append = [&](uint64_t raw) {
    if (is_signed)
      AppendSRational(data, raw);
    else
      AppendRational(data, raw);
  };
  if (v.vt == VT_UI8) {
    append(v.uhVal.QuadPart);
    return true;
  }
  if (v.vt == VT_I8) {
    append((uint64_t)v.hVal.QuadPart);
    return true;
  }
  if (v.vt == (VT_VECTOR | VT_UI8)) {
    if (v.cauh.cElems == 0 || v.cauh.cElems > kMaxEntryBytes / 8 ||
        !v.cauh.pElems)
      return false;
    for (ULONG i = 0; i < v.cauh.cElems; ++i) append(v.cauh.pElems[i].QuadPart);
    return true;
  }
  if (v.vt == (VT_VECTOR | VT_I8)) {
    if (v.cah.cElems == 0 || v.cah.cElems > kMaxEntryBytes / 8 || !v.cah.pElems)
      return false;
    for (ULONG i = 0; i < v.cah.cElems; ++i)
      append((uint64_t)v.cah.pElems[i].QuadPart);
    return true;
  }
  if (v.vt == (VT_VECTOR | VT_UI4) && (v.caul.cElems % 2) == 0) {
    if (v.caul.cElems == 0 || v.caul.cElems > kMaxEntryBytes / 4 ||
        !v.caul.pElems)
      return false;
    for (ULONG i = 0; i + 1 < v.caul.cElems; i += 2) {
      uint64_t raw = ((uint64_t)v.caul.pElems[i + 1] << 32) | v.caul.pElems[i];
      append(raw);
    }
    return true;
  }
  if (v.vt == VT_UI4) {
    append(v.ulVal);  // n/1
    return true;
  }
  if (v.vt == VT_I4) {
    uint64_t raw = ((uint64_t)(uint32_t)1 << 32) | (uint32_t)v.lVal;
    append(raw);  // n/1
    return true;
  }
  return false;
}

bool ConvertProp(const PROPVARIANT& v, uint16_t type,
                 std::vector<uint8_t>* data, uint32_t* count) {
  data->clear();
  bool ok = false;
  switch (type) {
    case kTypeAscii:
      ok = PropToAscii(v, data);
      break;
    case kTypeByte:
    case kTypeUndefined:
      ok = PropToBytes(v, data);
      break;
    case kTypeShort:
      ok = PropToShorts(v, data);
      break;
    case kTypeLong:
      ok = PropToLongs(v, data, false);
      break;
    case kTypeSlong:
      ok = PropToLongs(v, data, true);
      break;
    case kTypeRational:
      ok = PropToRationals(v, data, false);
      break;
    case kTypeSrational:
      ok = PropToRationals(v, data, true);
      break;
    default:
      ok = false;
  }
  if (!ok || data->empty() || data->size() > kMaxEntryBytes) return false;
  uint32_t ts = TypeSize(type);
  if (ts == 0 || (data->size() % ts) != 0) return false;
  const size_t n_values = data->size() / ts;
  if (n_values == 0 || n_values > 0xFFFFFFFFull) return false;
  *count = (uint32_t)n_values;
  return true;
}

// Parses "/{ushort=1234}" (decimal or 0x hex) into a tag number. If the name
// contains several path components, the last "ushort=" is used.
bool ParseTagName(const wchar_t* name, uint16_t* tag) {
  if (!name) return false;
  const wchar_t* p = nullptr;
  for (const wchar_t* q = name; (q = wcsstr(q, L"ushort=")) != nullptr; q += 7)
    p = q;
  if (!p) return false;
  p += 7;
  wchar_t* end = nullptr;
  unsigned long v = wcstoul(p, &end, 0);
  if (end == p || v > 0xFFFF) return false;
  *tag = (uint16_t)v;
  return true;
}

struct Entry {
  uint16_t tag = 0;
  uint16_t type = 0;
  uint32_t count = 0;
  std::vector<uint8_t> data;
};

void CollectEntries(IWICMetadataQueryReader* reader, const TagDef* defs,
                    size_t ndefs, std::vector<Entry>* entries) {
  if (!reader) return;
  IEnumString* en = nullptr;
  if (FAILED(reader->GetEnumerator(&en)) || !en) return;
  LPOLESTR name = nullptr;
  ULONG fetched = 0;
  while (en->Next(1, &name, &fetched) == S_OK && fetched == 1 && name) {
    uint16_t tag = 0;
    if (ParseTagName(name, &tag)) {
      const TagDef* def = FindTag(defs, ndefs, tag);
      const bool duplicate =
          def && std::any_of(entries->begin(), entries->end(),
                             [tag](const Entry& e) { return e.tag == tag; });
      if (def && !duplicate) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(reader->GetMetadataByName(name, &v))) {
          Entry e;
          e.tag = def->tag;
          e.type = def->type;
          if (ConvertProp(v, def->type, &e.data, &e.count)) {
            entries->push_back(std::move(e));
          }
        }
        PropVariantClear(&v);
      }
    }
    CoTaskMemFree(name);
    name = nullptr;
  }
  en->Release();
}

ComPtr<IWICMetadataQueryReader> GetNestedReader(
    IWICMetadataQueryReader* root, LPCWSTR path) {
  ComPtr<IWICMetadataQueryReader> result;
  if (!root) return result;
  PROPVARIANT v;
  PropVariantInit(&v);
  if (SUCCEEDED(root->GetMetadataByName(path, &v)) && v.vt == VT_UNKNOWN &&
      v.punkVal) {
    v.punkVal->QueryInterface(IID_PPV_ARGS(&result));
  }
  PropVariantClear(&v);
  return result;
}

uint32_t IfdSize(const std::vector<Entry>& entries) {
  return 2 + 12 * (uint32_t)entries.size() + 4;
}

uint32_t Align4(uint32_t v) { return (v + 3u) & ~3u; }

bool SerializeExif(std::vector<Entry> ifd0, std::vector<Entry> exif,
                   std::vector<Entry> gps, std::vector<Entry> interop,
                   std::vector<uint8_t>* out) {
  if (ifd0.empty() && exif.empty() && gps.empty() && interop.empty())
    return false;

  // Pointer placeholders (filled in once offsets are known).
  auto add_pointer = [](std::vector<Entry>* list, uint16_t tag) {
    Entry e;
    e.tag = tag;
    e.type = kTypeLong;
    e.count = 1;
    e.data.assign(4, 0);
    list->push_back(std::move(e));
  };
  if (!exif.empty()) add_pointer(&ifd0, 34665);
  if (!gps.empty()) add_pointer(&ifd0, 34853);
  if (!interop.empty()) add_pointer(&exif, 40965);

  auto by_tag = [](const Entry& a, const Entry& b) { return a.tag < b.tag; };
  std::sort(ifd0.begin(), ifd0.end(), by_tag);
  std::sort(exif.begin(), exif.end(), by_tag);
  std::sort(gps.begin(), gps.end(), by_tag);
  std::sort(interop.begin(), interop.end(), by_tag);

  const uint32_t ifd0_off = 8;
  const uint32_t exif_off = exif.empty() ? 0 : ifd0_off + IfdSize(ifd0);
  const uint32_t gps_off = gps.empty() ? 0 : (exif.empty() ? ifd0_off + IfdSize(ifd0)
                                                           : exif_off + IfdSize(exif));
  uint32_t after_gps = ifd0_off + IfdSize(ifd0);
  if (!exif.empty()) after_gps = exif_off + IfdSize(exif);
  if (!gps.empty()) after_gps = gps_off + IfdSize(gps);
  const uint32_t interop_off = interop.empty() ? 0 : after_gps;
  uint32_t data_off = after_gps + (interop.empty() ? 0 : IfdSize(interop));
  data_off = Align4(data_off);

  auto patch_pointer = [](std::vector<Entry>* list, uint16_t tag, uint32_t value) {
    for (auto& e : *list) {
      if (e.tag == tag && e.type == kTypeLong && e.count == 1) {
        e.data[0] = (uint8_t)(value & 0xFF);
        e.data[1] = (uint8_t)((value >> 8) & 0xFF);
        e.data[2] = (uint8_t)((value >> 16) & 0xFF);
        e.data[3] = (uint8_t)((value >> 24) & 0xFF);
      }
    }
  };
  if (!exif.empty()) patch_pointer(&ifd0, 34665, exif_off);
  if (!gps.empty()) patch_pointer(&ifd0, 34853, gps_off);
  if (!interop.empty()) patch_pointer(&exif, 40965, interop_off);

  std::vector<std::vector<Entry>*> ifds = {&ifd0};
  if (!exif.empty()) ifds.push_back(&exif);
  if (!gps.empty()) ifds.push_back(&gps);
  if (!interop.empty()) ifds.push_back(&interop);

  std::vector<uint8_t> blob;
  blob.reserve(data_off);
  blob.push_back('I');
  blob.push_back('I');
  Put16(&blob, 42);
  Put32(&blob, 8);

  std::vector<std::pair<const std::vector<uint8_t>*, uint32_t>> pending;
  uint32_t next_data = data_off;
  for (auto* ifd : ifds) {
    Put16(&blob, (uint16_t)ifd->size());
    for (auto& e : *ifd) {
      Put16(&blob, e.tag);
      Put16(&blob, e.type);
      Put32(&blob, e.count);
      if (e.data.size() > 4) {
        Put32(&blob, next_data);
        pending.push_back({&e.data, next_data});
        next_data = Align4(next_data + (uint32_t)e.data.size());
      } else {
        uint8_t tmp[4] = {0, 0, 0, 0};
        memcpy(tmp, e.data.data(), e.data.size());
        blob.insert(blob.end(), tmp, tmp + 4);
      }
    }
    Put32(&blob, 0);  // next IFD
  }
  // Write out-of-line data in offset order.
  std::sort(pending.begin(), pending.end(),
            [](const auto& a, const auto& b) { return a.second < b.second; });
  for (auto& p : pending) {
    if (blob.size() < p.second) blob.resize(p.second, 0);
    blob.insert(blob.end(), p.first->begin(), p.first->end());
  }
  *out = std::move(blob);
  return true;
}

bool BuildExifFromWicImpl(IWICMetadataQueryReader* root,
                          std::vector<uint8_t>* out, bool drop_bulky) {
  ComPtr<IWICMetadataQueryReader> ifd0_reader = GetNestedReader(root, L"/ifd");
  if (!ifd0_reader) return false;
  ComPtr<IWICMetadataQueryReader> exif_reader =
      GetNestedReader(root, L"/ifd/{ushort=34665}");
  ComPtr<IWICMetadataQueryReader> gps_reader =
      GetNestedReader(root, L"/ifd/{ushort=34853}");
  ComPtr<IWICMetadataQueryReader> interop_reader =
      GetNestedReader(root, L"/ifd/{ushort=34665}/{ushort=40965}");
  if (!interop_reader && exif_reader) {
    interop_reader = GetNestedReader(exif_reader.Get(), L"/{ushort=40965}");
  }

  std::vector<Entry> ifd0, exif, gps, interop;
  CollectEntries(ifd0_reader.Get(), kIfd0Tags, std::size(kIfd0Tags), &ifd0);
  CollectEntries(exif_reader.Get(), kExifTags, std::size(kExifTags), &exif);
  CollectEntries(gps_reader.Get(), kGpsTags, std::size(kGpsTags), &gps);
  CollectEntries(interop_reader.Get(), kInteropTags, std::size(kInteropTags),
                 &interop);
  if (drop_bulky) {
    auto drop = [](std::vector<Entry>* list, uint16_t tag) {
      list->erase(std::remove_if(list->begin(), list->end(),
                                 [tag](const Entry& e) { return e.tag == tag; }),
                  list->end());
    };
    drop(&exif, 37500);  // MakerNote
    drop(&exif, 37510);  // UserComment
    drop(&exif, 41995);  // DeviceSettingDescription
    drop(&exif, 34856);  // OECF
    drop(&exif, 41484);  // SpatialFrequencyResponse
  }
  if (ifd0.empty() && exif.empty() && gps.empty() && interop.empty())
    return false;

  std::vector<uint8_t> tiff;
  if (!SerializeExif(ifd0, exif, gps, interop, &tiff)) return false;
  out->clear();
  out->push_back('E');
  out->push_back('x');
  out->push_back('i');
  out->push_back('f');
  out->push_back(0);
  out->push_back(0);
  out->insert(out->end(), tiff.begin(), tiff.end());
  return true;
}

}  // namespace

namespace {

// "http://ns.adobe.com/xap/1.0/" plus the terminating NUL (29 bytes).
const char kXmpNamespace[] = "http://ns.adobe.com/xap/1.0/";
// "http://ns.adobe.com/xmp/extension/" plus the terminating NUL (35 bytes).
const char kXmpExtensionNamespace[] = "http://ns.adobe.com/xmp/extension/";
constexpr size_t kJpegXmpPrefixBytes = sizeof(kXmpNamespace);
constexpr size_t kJpegExtXmpPrefixBytes = sizeof(kXmpExtensionNamespace);

// Converts a TIFF tag 700 PROPVARIANT into raw XMP bytes. WIC may expose the
// XMLPacket tag as a blob, a byte vector or a string.
XmpStatus PropToXmp(const PROPVARIANT& v, std::vector<uint8_t>* out) {
  out->clear();
  auto assign_bytes = [&](const uint8_t* p, size_t n) -> XmpStatus {
    if (!p || n == 0) return XmpStatus::kNone;
    if (n > kMaxXmpBytes) return XmpStatus::kTooLarge;
    out->assign(p, p + n);
    return XmpStatus::kOk;
  };
  switch (v.vt) {
    case VT_BLOB:
      return assign_bytes(v.blob.pBlobData, v.blob.cbSize);
    case (VT_VECTOR | VT_UI1):
      return assign_bytes(v.caub.pElems, v.caub.cElems);
    case VT_LPSTR: {
      if (!v.pszVal) return XmpStatus::kNone;
      return assign_bytes((const uint8_t*)v.pszVal, strlen(v.pszVal));
    }
    case VT_LPWSTR:
    case VT_BSTR: {
      const wchar_t* w = (v.vt == VT_BSTR) ? v.bstrVal : v.pwszVal;
      if (!w) return XmpStatus::kNone;
      int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
      if (n <= 0) return XmpStatus::kNone;
      if ((size_t)(n - 1) > kMaxXmpBytes) return XmpStatus::kTooLarge;
      std::string s((size_t)n, '\0');
      WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
      if (!s.empty() && s.back() == '\0') s.pop_back();
      if (s.empty()) return XmpStatus::kNone;
      out->assign(s.begin(), s.end());
      return XmpStatus::kOk;
    }
    default:
      return XmpStatus::kNone;
  }
}

// Parses an iTXt chunk looking for the XMP keyword "XML:com.adobe.xmp".
void ParsePngItxtXmp(const uint8_t* data, size_t len, std::vector<uint8_t>* xmp,
                     bool* compressed_invalid, bool* too_large) {
  static const char kKeyword[] = "XML:com.adobe.xmp";
  constexpr size_t kKeywordLen = sizeof(kKeyword) - 1;
  if (len < kKeywordLen + 1) return;
  const uint8_t* nul = (const uint8_t*)memchr(data, 0, len);
  if (!nul) return;
  const size_t kw_len = (size_t)(nul - data);
  if (kw_len != kKeywordLen || memcmp(data, kKeyword, kKeywordLen) != 0) return;
  size_t idx = kw_len + 1;
  if (idx + 2 > len) return;
  const uint8_t cflag = data[idx];
  const uint8_t cmethod = data[idx + 1];
  idx += 2;
  const uint8_t* p = (const uint8_t*)memchr(data + idx, 0, len - idx);
  if (!p) return;  // language tag
  idx = (size_t)(p - data) + 1;
  p = (const uint8_t*)memchr(data + idx, 0, len - idx);
  if (!p) return;  // translated keyword
  idx = (size_t)(p - data) + 1;
  const size_t text_len = len - idx;
  if (cflag == 1 && cmethod == 0) {
    if (text_len == 0) return;
    std::vector<uint8_t> inflated;
    const internal::ZlibStatus st =
        internal::InflateZlib(data + idx, text_len, kMaxXmpBytes, &inflated);
    if (st == internal::ZlibStatus::kTooLarge) {
      *too_large = true;
      return;
    }
    if (st != internal::ZlibStatus::kOk) {
      *compressed_invalid = true;
      return;
    }
    if (inflated.empty()) return;
    if (xmp->empty()) *xmp = std::move(inflated);
    return;
  }
  if (cflag != 0 || cmethod != 0) {
    *compressed_invalid = true;
    return;
  }
  if (text_len == 0) return;
  if (text_len > kMaxXmpBytes) {
    *too_large = true;
    return;
  }
  if (xmp->empty()) xmp->assign(data + idx, data + idx + text_len);
}

bool MatchPngTextKeyword(const uint8_t* data, size_t len, const char* keyword,
                         size_t keyword_len, size_t* value_pos) {
  if (len < keyword_len + 1) return false;
  const uint8_t* nul = (const uint8_t*)memchr(data, 0, len);
  if (!nul) return false;
  const size_t kw_len = (size_t)(nul - data);
  if (kw_len != keyword_len || memcmp(data, keyword, keyword_len) != 0)
    return false;
  *value_pos = kw_len + 1;
  return true;
}

void ParsePngTextXmp(const uint8_t* data, size_t len,
                     std::vector<uint8_t>* xmp, bool* too_large) {
  static const char kKeyword[] = "XML:com.adobe.xmp";
  constexpr size_t kKeywordLen = sizeof(kKeyword) - 1;
  size_t idx = 0;
  if (!MatchPngTextKeyword(data, len, kKeyword, kKeywordLen, &idx)) return;
  const size_t text_len = len - idx;
  if (text_len == 0) return;
  if (text_len > kMaxXmpBytes) {
    *too_large = true;
    return;
  }
  if (xmp->empty()) xmp->assign(data + idx, data + len);
}

void ParsePngZtxtXmp(const uint8_t* data, size_t len,
                     std::vector<uint8_t>* xmp, bool* compressed_invalid,
                     bool* too_large) {
  static const char kKeyword[] = "XML:com.adobe.xmp";
  constexpr size_t kKeywordLen = sizeof(kKeyword) - 1;
  size_t idx = 0;
  if (!MatchPngTextKeyword(data, len, kKeyword, kKeywordLen, &idx)) return;
  if (idx >= len) return;
  const uint8_t method = data[idx++];
  if (method != 0) {
    *compressed_invalid = true;
    return;
  }
  const size_t text_len = len - idx;
  if (text_len == 0) return;
  std::vector<uint8_t> inflated;
  const internal::ZlibStatus st =
      internal::InflateZlib(data + idx, text_len, kMaxXmpBytes, &inflated);
  if (st == internal::ZlibStatus::kTooLarge) {
    *too_large = true;
    return;
  }
  if (st != internal::ZlibStatus::kOk) {
    *compressed_invalid = true;
    return;
  }
  if (!inflated.empty() && xmp->empty()) *xmp = std::move(inflated);
}

constexpr size_t kExtXmpHeaderBytes = kJpegExtXmpPrefixBytes + 32 + 4 + 4;

struct ExtendedXmpSegment {
  std::string guid;  // normalized to upper-case ASCII hex
  uint32_t full_len = 0;
  uint32_t offset = 0;
  size_t chunk_len = 0;
  std::vector<uint8_t> payload;
};

bool ParseExtendedXmpSegment(const uint8_t* payload, size_t plen,
                             ExtendedXmpSegment* out) {
  if (plen < kExtXmpHeaderBytes) return false;
  const uint8_t* g = payload + kJpegExtXmpPrefixBytes;
  std::string guid;
  guid.reserve(32);
  for (size_t i = 0; i < 32; ++i) {
    uint8_t c = g[i];
    if (c >= 'a' && c <= 'f') c = (uint8_t)(c - 'a' + 'A');
    if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
    guid.push_back((char)c);
  }
  const uint8_t* p = payload + kJpegExtXmpPrefixBytes + 32;
  const uint32_t full_len = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                            ((uint32_t)p[2] << 8) | (uint32_t)p[3];
  const uint32_t offset = ((uint32_t)p[4] << 24) | ((uint32_t)p[5] << 16) |
                          ((uint32_t)p[6] << 8) | (uint32_t)p[7];
  const size_t chunk_len = plen - kExtXmpHeaderBytes;
  if (full_len == 0 || chunk_len == 0) return false;
  if ((uint64_t)offset + chunk_len > full_len) return false;
  out->guid = std::move(guid);
  out->full_len = full_len;
  out->offset = offset;
  out->chunk_len = chunk_len;
  out->payload.assign(payload, payload + plen);
  return true;
}

bool ContainsAsciiNoCase(const std::vector<uint8_t>& data, const char* needle,
                         size_t n) {
  if (n == 0 || data.size() < n) return false;
  for (size_t i = 0; i + n <= data.size(); ++i) {
    bool ok = true;
    for (size_t j = 0; j < n; ++j) {
      uint8_t a = data[i + j];
      uint8_t b = (uint8_t)needle[j];
      if (a >= 'A' && a <= 'Z') a = (uint8_t)(a - 'A' + 'a');
      if (b >= 'A' && b <= 'Z') b = (uint8_t)(b - 'A' + 'a');
      if (a != b) {
        ok = false;
        break;
      }
    }
    if (ok) return true;
  }
  return false;
}

}  // namespace

bool FitXmpPacketByTrimmingPadding(std::vector<uint8_t>* xmp,
                                   size_t max_bytes) {
  if (!xmp) return false;
  if (xmp->size() <= max_bytes) return true;
  const uint8_t* d = xmp->data();
  const size_t n = xmp->size();
  auto is_space = [](uint8_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
  };
  size_t start = 0;
  if (n >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) start = 3;
  while (start < n && is_space(d[start])) ++start;
  static const char kBegin[] = "<?xpacket begin";
  const size_t begin_len = sizeof(kBegin) - 1;
  if (start + begin_len > n || memcmp(d + start, kBegin, begin_len) != 0)
    return false;

  static const char kEnd[] = "<?xpacket end";
  const size_t end_len = sizeof(kEnd) - 1;
  size_t pi = n;
  if (n >= end_len) {
    for (size_t i = n - end_len + 1; i-- > 0;) {
      if (memcmp(d + i, kEnd, end_len) == 0) {
        pi = i;
        break;
      }
    }
  }
  if (pi == n) return false;
  size_t close = pi + end_len;
  while (close + 1 < n && !(d[close] == '?' && d[close + 1] == '>')) ++close;
  if (close + 1 >= n || d[close] != '?' || d[close + 1] != '>') return false;
  for (size_t i = close + 2; i < n; ++i) {
    if (!is_space(d[i])) return false;
  }
  size_t ws = pi;
  while (ws > 0 && is_space(d[ws - 1])) --ws;
  const size_t excess = n - max_bytes;
  if (excess > pi - ws) return false;
  xmp->erase(xmp->begin() + (ptrdiff_t)(pi - excess),
             xmp->begin() + (ptrdiff_t)pi);
  return xmp->size() <= max_bytes;
}

void ExtractMetadataFromJpegFile(
    const std::wstring& path, std::vector<uint8_t>* exif,
    std::vector<uint8_t>* xmp, std::vector<std::string>* warnings,
    std::vector<std::vector<uint8_t>>* extended_xmp) {
  exif->clear();
  xmp->clear();
  if (extended_xmp) extended_xmp->clear();
  internal::MetadataReader reader;
  if (!reader.Open(path, kMetadataReadLimit)) return;
  uint8_t soi[2] = {};
  if (!reader.ReadAt(0, soi, sizeof(soi)) || soi[0] != 0xFF ||
      soi[1] != 0xD8) {
    return;
  }
  uint64_t pos = 2;
  bool saw_extended_xmp = false;
  bool extended_too_large = false;
  size_t extended_bytes = 0;
  std::vector<std::vector<uint8_t>> extended_segments;
  bool xmp_too_large = false;
  while (pos + 4 <= reader.size()) {
    uint8_t b = 0;
    if (!reader.ReadByte(pos, &b) || b != 0xFF) {
      ++pos;
      continue;
    }
    while (pos < reader.size() && reader.ReadByte(pos, &b) && b == 0xFF) {
      ++pos;
    }
    if (pos >= reader.size()) break;
    const uint8_t marker = b;
    ++pos;
    if (marker == 0x00 || marker == 0x01 || marker == 0xD8 ||
        (marker >= 0xD0 && marker <= 0xD7)) {
      continue;
    }
    if (marker == 0xD9 || marker == 0xDA) break;
    if (pos + 2 > reader.size()) break;
    uint8_t lb[2] = {};
    if (!reader.ReadAt(pos, lb, sizeof(lb))) break;
    const size_t len = ((size_t)lb[0] << 8) | lb[1];
    if (len < 2 || pos + len > reader.size()) break;
    const size_t plen = len - 2;
    if (marker == 0xE1) {
      std::vector<uint8_t> payload;
      if (!reader.ReadVector(pos + 2, plen, &payload)) break;
      if (exif->empty() && plen >= 6 &&
          memcmp(payload.data(), "Exif\0\0", 6) == 0) {
        exif->assign(payload.begin(), payload.end());
      } else if (xmp->empty() && plen >= kJpegXmpPrefixBytes &&
                 memcmp(payload.data(), kXmpNamespace,
                        kJpegXmpPrefixBytes) == 0) {
        const size_t xlen = plen - kJpegXmpPrefixBytes;
        if (xlen > 0) {
          if (xlen > kMaxXmpBytes) {
            xmp_too_large = true;
          } else {
            xmp->assign(payload.begin() + kJpegXmpPrefixBytes, payload.end());
          }
        }
      } else if (plen >= kJpegExtXmpPrefixBytes &&
                 memcmp(payload.data(), kXmpExtensionNamespace,
                        kJpegExtXmpPrefixBytes) == 0) {
        saw_extended_xmp = true;
        if (extended_xmp && !extended_too_large) {
          if (plen > kMaxXmpBytes - extended_bytes) {
            extended_too_large = true;
            extended_segments.clear();
          } else {
            extended_segments.push_back(std::move(payload));
            extended_bytes += plen;
          }
        }
      }
    }
    pos += len;
  }
  bool extended_malformed = false;
  bool extended_inconsistent = false;
  if (extended_xmp) {
    extended_xmp->clear();
    if (saw_extended_xmp && !xmp->empty() && !extended_too_large) {
      std::vector<ExtendedXmpSegment> segs;
      segs.reserve(extended_segments.size());
      bool ok = !extended_segments.empty();
      for (const auto& raw : extended_segments) {
        ExtendedXmpSegment seg;
        if (!ParseExtendedXmpSegment(raw.data(), raw.size(), &seg)) {
          ok = false;
          break;
        }
        segs.push_back(std::move(seg));
      }
      if (!ok) {
        extended_malformed = true;
      } else {
        const std::string guid = segs[0].guid;
        const uint32_t full_len = segs[0].full_len;
        for (const auto& s : segs) {
          if (s.guid != guid || s.full_len != full_len) {
            extended_inconsistent = true;
            break;
          }
        }
        if (!extended_inconsistent) {
          std::sort(segs.begin(), segs.end(),
                    [](const ExtendedXmpSegment& a,
                       const ExtendedXmpSegment& b) {
                      return a.offset < b.offset;
                    });
          uint64_t covered = 0;
          for (const auto& s : segs) {
            if (s.offset != covered) {
              extended_inconsistent = true;
              break;
            }
            covered += s.chunk_len;
          }
          if (covered != full_len) extended_inconsistent = true;
        }
        if (!extended_inconsistent &&
            (!ContainsAsciiNoCase(*xmp, "HasExtendedXMP", 14) ||
             !ContainsAsciiNoCase(*xmp, guid.c_str(), guid.size()))) {
          extended_inconsistent = true;
        }
        if (!extended_inconsistent) {
          extended_xmp->reserve(segs.size());
          for (auto& s : segs)
            extended_xmp->push_back(std::move(s.payload));
        }
      }
    }
  }
  if (warnings) {
    if (xmp_too_large && xmp->empty()) {
      warnings->push_back("XMP data is too large; XMP was skipped");
    }
    if (extended_xmp) {
      if (saw_extended_xmp) {
        if (xmp->empty()) {
          warnings->push_back(
              "Extended XMP was ignored because the main XMP packet is "
              "missing; XMP was skipped");
        } else if (extended_too_large) {
          warnings->push_back(
              "Extended XMP is too large; only the main XMP packet was kept");
        } else if (extended_malformed) {
          warnings->push_back(
              "Extended XMP segments are malformed; only the main XMP packet "
              "was kept");
        } else if (extended_inconsistent) {
          warnings->push_back(
              "Extended XMP is inconsistent with the main XMP packet; only "
              "the main XMP packet was kept");
        }
      }
    } else if (saw_extended_xmp) {
      warnings->push_back(
          xmp->empty()
              ? "Extended XMP is not supported; XMP was skipped"
              : "Extended XMP is not supported; only the main XMP packet was "
                "kept");
    }
  }
}

void ExtractMetadataFromPngFile(const std::wstring& path,
                                std::vector<uint8_t>* exif,
                                std::vector<uint8_t>* xmp,
                                std::vector<std::string>* warnings) {
  exif->clear();
  xmp->clear();
  internal::MetadataReader reader;
  if (!reader.Open(path, kMetadataReadLimit)) return;
  static const uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  uint8_t sig[8] = {};
  if (!reader.ReadAt(0, sig, sizeof(sig)) ||
      memcmp(sig, kSig, sizeof(kSig)) != 0) {
    return;
  }
  uint64_t pos = 8;
  bool compressed_invalid = false;
  bool xmp_too_large = false;
  bool exif_too_large = false;
  while (pos + 12 <= reader.size()) {
    uint8_t hdr[8] = {};
    if (!reader.ReadAt(pos, hdr, sizeof(hdr))) break;
    const uint32_t len = ((uint32_t)hdr[0] << 24) |
                         ((uint32_t)hdr[1] << 16) |
                         ((uint32_t)hdr[2] << 8) | hdr[3];
    const uint8_t* type = hdr + 4;
    if ((uint64_t)len > reader.size() - pos - 12) break;
    if (memcmp(type, "IEND", 4) == 0) break;
    const bool is_exif = memcmp(type, "eXIf", 4) == 0;
    const bool is_itxt = memcmp(type, "iTXt", 4) == 0;
    const bool is_text = memcmp(type, "tEXt", 4) == 0;
    const bool is_ztxt = memcmp(type, "zTXt", 4) == 0;
    if (is_exif || is_itxt || is_text || is_ztxt) {
      std::vector<uint8_t> data;
      if (!reader.ReadVector(pos + 8, len, &data)) break;
      if (is_exif) {
        if (exif->empty()) {
          const uint8_t* p = data.data();
          size_t n = len;
          if (n >= 6 && memcmp(p, "Exif\0\0", 6) == 0) {
            p += 6;
            n -= 6;
          }
          // Keep larger payloads for formats that can carry them; JPEG callers
          // still enforce the APP1 marker limit.
          if (n >= 8) {
            if (n + 6 <= kMaxExifBytes) {
              exif->insert(exif->end(), {'E', 'x', 'i', 'f', 0, 0});
              exif->insert(exif->end(), p, p + n);
            } else {
              exif_too_large = true;
            }
          }
        }
      } else if (is_itxt) {
        if (xmp->empty()) {
          ParsePngItxtXmp(data.data(), len, xmp, &compressed_invalid,
                          &xmp_too_large);
        }
      } else if (is_text) {
        if (xmp->empty()) ParsePngTextXmp(data.data(), len, xmp, &xmp_too_large);
      } else if (is_ztxt) {
        if (xmp->empty()) {
          ParsePngZtxtXmp(data.data(), len, xmp, &compressed_invalid,
                          &xmp_too_large);
        }
      }
    }
    pos += 12 + (uint64_t)len;
  }
  if (warnings) {
    if (exif_too_large && exif->empty()) {
      warnings->push_back("PNG eXIf is too large; EXIF was skipped");
    }
    if (xmp->empty()) {
      if (xmp_too_large) {
        warnings->push_back("XMP data is too large; XMP was skipped");
      } else if (compressed_invalid) {
        warnings->push_back(
            "compressed PNG text XMP is corrupted; XMP was skipped");
      }
    }
  }
}

XmpStatus ExtractXmpFromTiffWic(IWICMetadataQueryReader* root,
                                std::vector<uint8_t>* out) {
  out->clear();
  if (!root) return XmpStatus::kNone;
  PROPVARIANT v;
  PropVariantInit(&v);
  XmpStatus st = XmpStatus::kNone;
  if (SUCCEEDED(root->GetMetadataByName(L"/ifd/{ushort=700}", &v))) {
    st = PropToXmp(v, out);
  }
  PropVariantClear(&v);
  return st;
}

XmpStatus ExtractXmpFromTiffFile(const std::wstring& path,
                                 std::vector<uint8_t>* out) {
  out->clear();
  std::vector<uint8_t> header;
  if (!ReadFileRange(path, 0, 8, &header)) return XmpStatus::kNone;
  bool little_endian = false;
  if (header[0] == 'I' && header[1] == 'I') {
    little_endian = true;
  } else if (header[0] == 'M' && header[1] == 'M') {
    little_endian = false;
  } else {
    return XmpStatus::kNone;
  }
  auto u16 = [&](const uint8_t* p) -> uint32_t {
    if (little_endian) return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
    return ((uint32_t)p[0] << 8) | p[1];
  };
  auto u32 = [&](const uint8_t* p) -> uint32_t {
    if (little_endian) {
      return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
             ((uint32_t)p[3] << 24);
    }
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
  };
  // Classic TIFF only; BigTIFF (magic 43) is left to the WIC path.
  if (u16(header.data() + 2) != 42) return XmpStatus::kNone;
  const uint64_t ifd0 = u32(header.data() + 4);
  if (ifd0 < 8) return XmpStatus::kNone;
  std::vector<uint8_t> count_buf;
  if (!ReadFileRange(path, ifd0, 2, &count_buf)) return XmpStatus::kNone;
  const uint32_t count = u16(count_buf.data());
  if (count == 0 || count > 65535) return XmpStatus::kNone;
  // Reads only the IFD0 entry table and the tag value itself, so this works
  // regardless of the total TIFF size (e.g. multi-hundred-megabyte images).
  std::vector<uint8_t> entries;
  if (!ReadFileRange(path, ifd0 + 2, (size_t)count * 12, &entries))
    return XmpStatus::kNone;
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* e = entries.data() + (size_t)i * 12;
    if (u16(e) != 700) continue;
    const uint32_t type = u16(e + 2);
    const uint32_t n = u32(e + 4);
    if (type != 1 && type != 2 && type != 7) return XmpStatus::kNone;
    if (n == 0) return XmpStatus::kNone;
    if (n > kMaxXmpBytes) return XmpStatus::kTooLarge;
    if (n <= 4) {
      out->assign(e + 8, e + 8 + n);
      return XmpStatus::kOk;
    }
    const uint64_t off = u32(e + 8);
    if (off == 0) return XmpStatus::kNone;
    std::vector<uint8_t> value;
    if (!ReadFileRange(path, off, n, &value)) return XmpStatus::kNone;
    *out = std::move(value);
    return XmpStatus::kOk;
  }
  return XmpStatus::kNone;
}

JpegMarkerPresence ScanJpegMarkers(const std::vector<uint8_t>& jpeg) {
  JpegMarkerPresence p;
  if (jpeg.size() < 4 || jpeg[0] != 0xFF || jpeg[1] != 0xD8) return p;
  size_t pos = 2;
  while (pos + 4 <= jpeg.size()) {
    if (jpeg[pos] != 0xFF) {
      ++pos;
      continue;
    }
    while (pos < jpeg.size() && jpeg[pos] == 0xFF) ++pos;
    if (pos >= jpeg.size()) break;
    const uint8_t marker = jpeg[pos++];
    if (marker == 0x00 || marker == 0x01 || marker == 0xD8 ||
        (marker >= 0xD0 && marker <= 0xD7)) {
      continue;
    }
    if (marker == 0xD9 || marker == 0xDA) break;
    if (pos + 2 > jpeg.size()) break;
    const size_t len = ((size_t)jpeg[pos] << 8) | jpeg[pos + 1];
    if (len < 2 || pos + len > jpeg.size()) break;
    const uint8_t* payload = jpeg.data() + pos + 2;
    const size_t plen = len - 2;
    if (marker == 0xE1) {
      if (plen >= 6 && memcmp(payload, "Exif\0\0", 6) == 0) {
        p.exif = true;
      } else if (plen >= kJpegXmpPrefixBytes &&
                 memcmp(payload, kXmpNamespace, kJpegXmpPrefixBytes) == 0) {
        p.xmp = true;
      }
    } else if (marker == 0xE2) {
      if (plen >= 12 && memcmp(payload, "ICC_PROFILE\0", 12) == 0) {
        p.icc = true;
      }
    }
    pos += len;
    if (p.exif && p.xmp && p.icc) break;
  }
  return p;
}

bool BuildExifFromWic(IWICMetadataQueryReader* root,
                      std::vector<uint8_t>* out) {
  if (!root) return false;
  std::vector<uint8_t> blob;
  if (!BuildExifFromWicImpl(root, &blob, false)) return false;
  // APP1 segment payload limit is 65533 bytes; keep some margin.
  if (blob.size() > 65000) {
    blob.clear();
    if (!BuildExifFromWicImpl(root, &blob, true)) return false;
    if (blob.size() > 65000) return false;
  }
  *out = std::move(blob);
  return true;
}

bool IsValidExifTiff(const uint8_t* tiff, size_t size) {
  if (!tiff || size < 14) return false;
  bool little_endian = false;
  if (tiff[0] == 'I' && tiff[1] == 'I') {
    little_endian = true;
  } else if (!(tiff[0] == 'M' && tiff[1] == 'M')) {
    return false;
  }
  auto u16 = [&](const uint8_t* p) -> uint32_t {
    if (little_endian) return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
    return ((uint32_t)p[0] << 8) | p[1];
  };
  auto u32 = [&](const uint8_t* p) -> uint32_t {
    if (little_endian) {
      return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
             ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    }
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
  };
  if (u16(tiff + 2) != 42) return false;
  const uint64_t ifd0 = u32(tiff + 4);
  if (ifd0 < 8 || ifd0 + 2 > size) return false;
  const uint32_t count = u16(tiff + ifd0);
  if (count == 0 || count > 4096) return false;
  const uint64_t ifd_end = ifd0 + 2 + (uint64_t)count * 12 + 4;
  return ifd_end <= size;
}

bool IsValidExifPayload(const std::vector<uint8_t>& exif_payload) {
  if (exif_payload.size() <= 6 ||
      memcmp(exif_payload.data(), "Exif\0\0", 6) != 0) {
    return false;
  }
  return IsValidExifTiff(exif_payload.data() + 6, exif_payload.size() - 6);
}

uint8_t ExifOrientation(const std::vector<uint8_t>& exif_payload) {
  if (exif_payload.size() < 6 + 8 || memcmp(exif_payload.data(), "Exif\0\0", 6) != 0)
    return 1;
  const uint8_t* tiff = exif_payload.data() + 6;
  const size_t n = exif_payload.size() - 6;
  auto u16 = [&](size_t off) -> uint32_t {
    return ((uint32_t)tiff[off] << 8) | tiff[off + 1];
  };
  auto u32 = [&](size_t off) -> uint32_t {
    return ((uint32_t)tiff[off] << 24) | ((uint32_t)tiff[off + 1] << 16) |
           ((uint32_t)tiff[off + 2] << 8) | tiff[off + 3];
  };
  auto r16 = [&](size_t off) -> uint32_t {
    if (tiff[0] == 'I') return (uint32_t)tiff[off] | ((uint32_t)tiff[off + 1] << 8);
    return u16(off);
  };
  auto r32 = [&](size_t off) -> uint32_t {
    if (tiff[0] == 'I') {
      return (uint32_t)tiff[off] | ((uint32_t)tiff[off + 1] << 8) |
             ((uint32_t)tiff[off + 2] << 16) | ((uint32_t)tiff[off + 3] << 24);
    }
    return u32(off);
  };
  if (!((tiff[0] == 'I' && tiff[1] == 'I') ||
        (tiff[0] == 'M' && tiff[1] == 'M')))
    return 1;
  if (r16(2) != 42) return 1;
  const size_t ifd0 = r32(4);
  if (ifd0 < 8 || ifd0 + 2 > n) return 1;
  const size_t count = r16(ifd0);
  if (count == 0 || count > 4096) return 1;
  if (ifd0 + 2 + count * 12 > n) return 1;
  for (size_t i = 0; i < count; ++i) {
    const size_t e = ifd0 + 2 + i * 12;
    if (r16(e) == 274 && r16(e + 2) == 3 && r32(e + 4) >= 1) {
      const uint32_t v = r16(e + 8);
      return (v >= 1 && v <= 8) ? (uint8_t)v : 1;
    }
  }
  return 1;
}

}  // namespace pl
