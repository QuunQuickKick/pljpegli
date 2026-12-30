// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// IPTC-NAA (IIM) extraction from JPEG APP13 Photoshop IRB segments and classic
// TIFF files, and construction of a minimal Photoshop APP13 payload.
#include "pl/iptc.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "pl/file_io.h"

namespace pl {
namespace {

constexpr size_t kMetadataReadLimit = 64ull << 20;
constexpr uint16_t kIptcResourceId = 0x0404;
constexpr char kPhotoshopPrefix[] = "Photoshop 3.0";
constexpr size_t kPhotoshopPrefixBytes = sizeof(kPhotoshopPrefix);  // incl. NUL

uint16_t Be16(const uint8_t* p) {
  return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

uint32_t Be32(const uint8_t* p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

uint16_t Le16(const uint8_t* p) {
  return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

uint32_t Le32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

void AddWarning(std::vector<std::string>* warnings, const char* text) {
  if (warnings) warnings->push_back(text);
}

enum class IrbStatus {
  kFound,
  kNotFound,
  kMalformed,
  kTooLarge,
};

// Parses Photoshop Image Resource Blocks (8BIM) and returns the first 0x0404
// resource payload.
IrbStatus ParsePhotoshopIrb(const std::vector<uint8_t>& irb,
                            std::vector<uint8_t>* iptc) {
  size_t pos = 0;
  while (pos < irb.size()) {
    if (irb.size() - pos < 4) return IrbStatus::kMalformed;
    if (std::memcmp(irb.data() + pos, "8BIM", 4) != 0)
      return IrbStatus::kMalformed;
    pos += 4;
    if (irb.size() - pos < 2) return IrbStatus::kMalformed;
    const uint16_t id = Be16(irb.data() + pos);
    pos += 2;
    if (irb.size() - pos < 1) return IrbStatus::kMalformed;
    const size_t name_len = irb[pos++];
    if (irb.size() - pos < name_len) return IrbStatus::kMalformed;
    pos += name_len;
    if ((1 + name_len) & 1u) {
      if (irb.size() - pos < 1) return IrbStatus::kMalformed;
      ++pos;
    }
    if (irb.size() - pos < 4) return IrbStatus::kMalformed;
    const uint32_t data_size = Be32(irb.data() + pos);
    pos += 4;
    if (data_size > irb.size() - pos) return IrbStatus::kMalformed;
    if (id == kIptcResourceId) {
      if (data_size > kMaxIptcBytes) return IrbStatus::kTooLarge;
      if (data_size == 0) return IrbStatus::kNotFound;
      iptc->assign(irb.data() + pos, irb.data() + pos + data_size);
      return IrbStatus::kFound;
    }
    pos += data_size;
    if (data_size & 1u) {
      if (irb.size() - pos < 1) return IrbStatus::kMalformed;
      ++pos;
    }
  }
  return IrbStatus::kNotFound;
}

bool ParseTiffIptcTag(uint16_t type, const std::vector<uint8_t>& raw,
                      std::vector<uint8_t>* iptc) {
  if (raw.empty()) return false;
  std::vector<uint8_t> data = raw;
  // Photoshop usually writes tag 33723 as LONG values. Depending on the
  // writer the raw file bytes may already be the IIM byte stream or each
  // 4-byte group may be byte-swapped by the TIFF byte order. Normalize when
  // the raw bytes do not start with the IPTC tag marker (0x1C).
  if ((type == 4 || type == 9) && data.size() >= 4 && data[0] != 0x1C &&
      (data.size() % 4) == 0) {
    std::vector<uint8_t> swapped = data;
    for (size_t i = 0; i < swapped.size(); i += 4) {
      std::swap(swapped[i], swapped[i + 3]);
      std::swap(swapped[i + 1], swapped[i + 2]);
    }
    if (swapped[0] == 0x1C) data = std::move(swapped);
  }
  *iptc = std::move(data);
  return true;
}

struct TiffTagValue {
  uint16_t type = 0;
  uint32_t count = 0;
  std::vector<uint8_t> data;
};

size_t TiffTypeSize(uint16_t type) {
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
    case 13:
      return 4;
    case 5:
    case 10:
    case 12:
      return 8;
    default:
      return 0;
  }
}

bool ReadTiffIptcTags(const std::wstring& path,
                      std::vector<TiffTagValue>* tag_33723,
                      std::vector<TiffTagValue>* tag_34377,
                      bool* too_large) {
  std::vector<uint8_t> header;
  if (!ReadFileRange(path, 0, 8, &header)) return false;
  bool le = false;
  if (header[0] == 'I' && header[1] == 'I') {
    le = true;
  } else if (header[0] == 'M' && header[1] == 'M') {
    le = false;
  } else {
    return false;
  }
  const uint16_t magic = le ? Le16(header.data() + 2) : Be16(header.data() + 2);
  if (magic != 42) return false;  // BigTIFF or invalid
  const uint32_t ifd0 = le ? Le32(header.data() + 4) : Be32(header.data() + 4);
  if (ifd0 < 8) return false;
  std::vector<uint8_t> count_buf;
  if (!ReadFileRange(path, ifd0, 2, &count_buf)) return false;
  const uint32_t count = le ? Le16(count_buf.data()) : Be16(count_buf.data());
  if (count == 0 || count > 4096) return false;
  std::vector<uint8_t> table;
  if (!ReadFileRange(path, (uint64_t)ifd0 + 2, (size_t)count * 12, &table))
    return false;
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* e = table.data() + (size_t)i * 12;
    const uint16_t tag = le ? Le16(e) : Be16(e);
    if (tag != 33723 && tag != 34377) continue;
    TiffTagValue v;
    v.type = le ? Le16(e + 2) : Be16(e + 2);
    v.count = le ? Le32(e + 4) : Be32(e + 4);
    const size_t ts = TiffTypeSize(v.type);
    if (ts == 0 || v.count == 0) continue;
    const uint64_t bytes = (uint64_t)v.count * ts;
    if (bytes > kMaxIptcBytes) {
      *too_large = true;
      continue;
    }
    if (bytes <= 4) {
      v.data.assign(e + 8, e + 8 + (size_t)bytes);
    } else {
      const uint32_t offset = le ? Le32(e + 8) : Be32(e + 8);
      if (!ReadFileRange(path, offset, (size_t)bytes, &v.data)) continue;
    }
    if (tag == 34377) {
      tag_34377->push_back(std::move(v));
    } else {
      tag_33723->push_back(std::move(v));
    }
  }
  return true;
}

}  // namespace

bool ExtractIptcFromJpegFile(const std::wstring& path,
                             std::vector<uint8_t>* iptc,
                             std::vector<std::string>* warnings) {
  iptc->clear();
  std::vector<uint8_t> bytes;
  if (!ReadFilePrefix(path, kMetadataReadLimit, &bytes)) return false;
  if (bytes.size() < 4 || bytes[0] != 0xFF || bytes[1] != 0xD8) return false;
  size_t pos = 2;
  std::vector<uint8_t> irb;
  bool too_large = false;
  while (pos + 4 <= bytes.size()) {
    if (bytes[pos] != 0xFF) {
      ++pos;
      continue;
    }
    while (pos < bytes.size() && bytes[pos] == 0xFF) ++pos;
    if (pos >= bytes.size()) break;
    const uint8_t marker = bytes[pos++];
    if (marker == 0x00 || marker == 0x01 || marker == 0xD8 ||
        (marker >= 0xD0 && marker <= 0xD7)) {
      continue;
    }
    if (marker == 0xD9 || marker == 0xDA) break;
    if (pos + 2 > bytes.size()) break;
    const size_t len = ((size_t)bytes[pos] << 8) | bytes[pos + 1];
    if (len < 2 || pos + len > bytes.size()) break;
    const uint8_t* payload = bytes.data() + pos + 2;
    const size_t plen = len - 2;
    if (marker == 0xED && plen >= kPhotoshopPrefixBytes &&
        std::memcmp(payload, kPhotoshopPrefix, kPhotoshopPrefixBytes) == 0) {
      const size_t add = plen - kPhotoshopPrefixBytes;
      if (add > kMaxIptcBytes - irb.size()) {
        too_large = true;
        break;
      }
      irb.insert(irb.end(), payload + kPhotoshopPrefixBytes, payload + plen);
    }
    pos += len;
  }
  if (too_large) {
    AddWarning(warnings, "Photoshop IRB is too large; IPTC was skipped");
    return false;
  }
  if (irb.empty()) return false;
  const IrbStatus st = ParsePhotoshopIrb(irb, iptc);
  if (st == IrbStatus::kFound) return true;
  if (st == IrbStatus::kTooLarge) {
    AddWarning(warnings, "IPTC data is too large; IPTC was skipped");
  } else if (st == IrbStatus::kMalformed) {
    AddWarning(warnings, "Photoshop IRB is malformed; IPTC was skipped");
  }
  return false;
}

bool ExtractIptcFromTiffFile(const std::wstring& path,
                             std::vector<uint8_t>* iptc,
                             std::vector<std::string>* warnings) {
  iptc->clear();
  std::vector<TiffTagValue> t33723, t34377;
  bool too_large = false;
  if (!ReadTiffIptcTags(path, &t33723, &t34377, &too_large)) {
    if (too_large) AddWarning(warnings, "IPTC data is too large; IPTC was skipped");
    return false;
  }
  if (too_large) {
    AddWarning(warnings, "IPTC data is too large; IPTC was skipped");
    return false;
  }
  bool malformed = false;
  for (const TiffTagValue& v : t34377) {
    const IrbStatus st = ParsePhotoshopIrb(v.data, iptc);
    if (st == IrbStatus::kFound) return true;
    if (st == IrbStatus::kTooLarge) {
      AddWarning(warnings, "IPTC data is too large; IPTC was skipped");
      return false;
    }
    if (st == IrbStatus::kMalformed) malformed = true;
  }
  for (const TiffTagValue& v : t33723) {
    if (ParseTiffIptcTag(v.type, v.data, iptc)) return true;
  }
  if (malformed)
    AddWarning(warnings, "Photoshop IRB is malformed; IPTC was skipped");
  return false;
}

bool BuildIptcPhotoshopApp13Payload(const std::vector<uint8_t>& iptc,
                                    std::vector<uint8_t>* payload) {
  payload->clear();
  if (iptc.empty()) return false;
  const size_t padded = iptc.size() + (iptc.size() & 1u);
  const size_t total =
      kPhotoshopPrefixBytes + 4 + 2 + 2 + 4 + padded;
  if (total > kMaxApp13Payload || iptc.size() > 0xFFFFFFFFu) return false;
  payload->reserve(total);
  payload->insert(payload->end(), kPhotoshopPrefix,
                  kPhotoshopPrefix + kPhotoshopPrefixBytes);
  payload->insert(payload->end(), {'8', 'B', 'I', 'M'});
  payload->push_back(0x04);
  payload->push_back(0x04);
  payload->push_back(0);
  payload->push_back(0);  // empty Pascal name + pad
  const uint32_t size = (uint32_t)iptc.size();
  payload->push_back((uint8_t)(size >> 24));
  payload->push_back((uint8_t)(size >> 16));
  payload->push_back((uint8_t)(size >> 8));
  payload->push_back((uint8_t)size);
  payload->insert(payload->end(), iptc.begin(), iptc.end());
  if (iptc.size() & 1u) payload->push_back(0);
  return true;
}

}  // namespace pl
