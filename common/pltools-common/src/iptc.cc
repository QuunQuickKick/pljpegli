// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// IPTC-NAA (IIM) extraction from JPEG APP13 Photoshop IRB segments and classic
// TIFF files, and construction of a minimal Photoshop APP13 payload.
#include "pl/iptc.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "inflate.h"
#include "metadata_reader.h"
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
  internal::MetadataReader reader;
  if (!reader.Open(path, kMetadataReadLimit)) return false;
  uint8_t soi[2] = {};
  if (!reader.ReadAt(0, soi, sizeof(soi)) || soi[0] != 0xFF ||
      soi[1] != 0xD8) {
    return false;
  }
  uint64_t pos = 2;
  std::vector<uint8_t> irb;
  bool too_large = false;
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
    if (marker == 0xED && plen >= kPhotoshopPrefixBytes) {
      std::vector<uint8_t> payload;
      if (!reader.ReadVector(pos + 2, plen, &payload)) break;
      if (std::memcmp(payload.data(), kPhotoshopPrefix,
                      kPhotoshopPrefixBytes) == 0) {
        const size_t add = plen - kPhotoshopPrefixBytes;
        if (add > kMaxIptcBytes - irb.size()) {
          too_large = true;
          break;
        }
        irb.insert(irb.end(), payload.begin() + kPhotoshopPrefixBytes,
                   payload.end());
      }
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
  bool malformed = false;
  for (const TiffTagValue& v : t34377) {
    const IrbStatus st = ParsePhotoshopIrb(v.data, iptc);
    if (st == IrbStatus::kFound) return true;
    if (st == IrbStatus::kTooLarge) too_large = true;
    if (st == IrbStatus::kMalformed) malformed = true;
  }
  for (const TiffTagValue& v : t33723) {
    if (ParseTiffIptcTag(v.type, v.data, iptc)) return true;
  }
  if (too_large) {
    AddWarning(warnings, "IPTC data is too large; IPTC was skipped");
  } else if (malformed) {
    AddWarning(warnings, "Photoshop IRB is malformed; IPTC was skipped");
  }
  return false;
}

namespace {

constexpr size_t kRawProfileTextLimit = 2 * kMaxIptcBytes + 65536;

enum class RawProfileStatus {
  kOk,
  kMalformed,
  kTooLarge,
};

bool IsHex(uint8_t c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
         (c >= 'A' && c <= 'F');
}

int HexValue(uint8_t c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return c - 'A' + 10;
}

bool IsSpaceByte(uint8_t c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// Decodes ImageMagick's raw profile text:
// "\n<name>\n<length>\n<hex data with optional whitespace>"
RawProfileStatus ParseRawProfileText(const std::vector<uint8_t>& text,
                                     std::vector<uint8_t>* iptc) {
  size_t pos = 0;
  if (text.empty() || text[0] != '\n') return RawProfileStatus::kMalformed;
  pos = 1;
  while (pos < text.size() && text[pos] != '\n') ++pos;
  if (pos >= text.size()) return RawProfileStatus::kMalformed;
  ++pos;
  while (pos < text.size() && IsSpaceByte(text[pos]) && text[pos] != '\n')
    ++pos;
  size_t digits = 0;
  while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
    ++digits;
    ++pos;
  }
  if (digits == 0 || pos >= text.size() || text[pos] != '\n')
    return RawProfileStatus::kMalformed;
  ++pos;
  std::vector<uint8_t> out;
  int high = -1;
  for (; pos < text.size(); ++pos) {
    const uint8_t c = text[pos];
    if (IsSpaceByte(c)) continue;
    if (!IsHex(c)) return RawProfileStatus::kMalformed;
    if (high < 0) {
      high = HexValue(c);
    } else {
      if (out.size() >= kMaxIptcBytes) return RawProfileStatus::kTooLarge;
      out.push_back((uint8_t)((high << 4) | HexValue(c)));
      high = -1;
    }
  }
  if (high >= 0 || out.empty()) return RawProfileStatus::kMalformed;
  *iptc = std::move(out);
  return RawProfileStatus::kOk;
}

}  // namespace

bool ExtractIptcFromPngFile(const std::wstring& path,
                            std::vector<uint8_t>* iptc,
                            std::vector<std::string>* warnings) {
  iptc->clear();
  static const uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  static const char kKeyword[] = "Raw profile type iptc";
  constexpr size_t kKeywordLen = sizeof(kKeyword) - 1;
  internal::MetadataReader reader;
  if (!reader.Open(path, kMetadataReadLimit)) return false;
  uint8_t sig[8] = {};
  if (!reader.ReadAt(0, sig, sizeof(sig)) ||
      std::memcmp(sig, kSig, sizeof(kSig)) != 0) {
    return false;
  }
  uint64_t pos = 8;
  while (pos + 12 <= reader.size()) {
    uint8_t hdr[8] = {};
    if (!reader.ReadAt(pos, hdr, sizeof(hdr))) break;
    const uint32_t len = ((uint32_t)hdr[0] << 24) |
                         ((uint32_t)hdr[1] << 16) |
                         ((uint32_t)hdr[2] << 8) | hdr[3];
    const uint8_t* type = hdr + 4;
    if ((uint64_t)len > reader.size() - pos - 12) break;
    if (std::memcmp(type, "IEND", 4) == 0) break;
    const bool is_itxt = std::memcmp(type, "iTXt", 4) == 0;
    const bool is_text = std::memcmp(type, "tEXt", 4) == 0;
    const bool is_ztxt = std::memcmp(type, "zTXt", 4) == 0;
    if (is_itxt || is_text || is_ztxt) {
      std::vector<uint8_t> chunk;
      if (!reader.ReadVector(pos + 8, len, &chunk)) break;
      const uint8_t* data = chunk.data();
      if (len >= kKeywordLen + 1 &&
          std::memcmp(data, kKeyword, kKeywordLen) == 0 &&
          data[kKeywordLen] == 0) {
        std::vector<uint8_t> text;
        bool too_large = false;
        bool corrupt = false;
        if (is_itxt) {
          size_t idx = kKeywordLen + 1;
          if (idx + 2 <= len) {
            const uint8_t cflag = data[idx];
            const uint8_t cmethod = data[idx + 1];
            idx += 2;
            const uint8_t* nul =
                (const uint8_t*)std::memchr(data + idx, 0, len - idx);
            if (nul) {
              idx = (size_t)(nul - data) + 1;
              nul = (const uint8_t*)std::memchr(data + idx, 0, len - idx);
              if (nul) {
                idx = (size_t)(nul - data) + 1;
                const size_t text_len = len - idx;
                if (cflag == 0 && cmethod == 0) {
                  if (text_len > kRawProfileTextLimit) {
                    too_large = true;
                  } else {
                    text.assign(data + idx, data + len);
                  }
                } else if (cflag == 1 && cmethod == 0) {
                  const internal::ZlibStatus st = internal::InflateZlib(
                      data + idx, text_len, kRawProfileTextLimit, &text);
                  if (st == internal::ZlibStatus::kTooLarge) {
                    too_large = true;
                  } else if (st != internal::ZlibStatus::kOk) {
                    corrupt = true;
                  }
                } else {
                  corrupt = true;
                }
              } else {
                corrupt = true;
              }
            } else {
              corrupt = true;
            }
          } else {
            corrupt = true;
          }
        } else if (is_text) {
          const size_t text_len = len - (kKeywordLen + 1);
          if (text_len > kRawProfileTextLimit) {
            too_large = true;
          } else {
            text.assign(data + kKeywordLen + 1, data + len);
          }
        } else {  // zTXt
          const size_t idx = kKeywordLen + 1;
          if (idx >= len || data[idx] != 0) {
            corrupt = true;
          } else {
            const size_t zlen = len - idx - 1;
            const internal::ZlibStatus st = internal::InflateZlib(
                data + idx + 1, zlen, kRawProfileTextLimit, &text);
            if (st == internal::ZlibStatus::kTooLarge) {
              too_large = true;
            } else if (st != internal::ZlibStatus::kOk) {
              corrupt = true;
            }
          }
        }
        if (too_large) {
          AddWarning(warnings, "IPTC data is too large; IPTC was skipped");
          return false;
        }
        if (corrupt) {
          AddWarning(warnings,
                     "compressed PNG text IPTC is corrupted; IPTC was skipped");
          return false;
        }
        const RawProfileStatus st = ParseRawProfileText(text, iptc);
        if (st == RawProfileStatus::kOk) return true;
        if (st == RawProfileStatus::kTooLarge) {
          AddWarning(warnings, "IPTC data is too large; IPTC was skipped");
        } else {
          AddWarning(warnings,
                     "PNG raw profile IPTC is malformed; IPTC was skipped");
        }
        return false;
      }
    }
    pos += 12 + (uint64_t)len;
  }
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
