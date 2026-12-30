// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Direct EXIF extraction from classic TIFF files. The WIC metadata reader
// rebuilds EXIF from a tag whitelist and drops MakerNote, Rating, LensModel
// and other entries. This parser reads the TIFF IFDs directly and serializes a
// compact EXIF APP1 payload while keeping those tags byte-for-byte.
#include "pl/exif.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include "pl/file_io.h"

namespace pl {
namespace {

constexpr size_t kMaxIfdEntries = 4096;
constexpr size_t kMaxTotalEntries = 16384;
constexpr size_t kMaxEntryBytes = kMaxExifBytes;

uint16_t Read16(const uint8_t* p, bool little_endian) {
  if (little_endian) return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
  return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

uint32_t Read32(const uint8_t* p, bool little_endian) {
  if (little_endian) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
  }
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

void Write16(uint8_t* p, uint16_t v, bool little_endian) {
  if (little_endian) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
  } else {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFF);
  }
}

void Write32(uint8_t* p, uint32_t v, bool little_endian) {
  if (little_endian) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
  } else {
    p[0] = (uint8_t)((v >> 24) & 0xFF);
    p[1] = (uint8_t)((v >> 16) & 0xFF);
    p[2] = (uint8_t)((v >> 8) & 0xFF);
    p[3] = (uint8_t)(v & 0xFF);
  }
}

void Put32(std::vector<uint8_t>* out, uint32_t v, bool little_endian) {
  uint8_t b[4];
  Write32(b, v, little_endian);
  out->insert(out->end(), b, b + 4);
}

// Reads a ranged slice of a TIFF file while keeping one handle open.
class TiffFile {
 public:
  explicit TiffFile(const std::wstring& path) : path_(path) {}
  ~TiffFile() {
    if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
  }

  bool Open() {
    h_ = CreateFileW(path_.c_str(), GENERIC_READ,
                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h_ == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    if (!GetFileSizeEx(h_, &size) || size.QuadPart < 0) return false;
    size_ = (uint64_t)size.QuadPart;
    return true;
  }

  uint64_t size() const { return size_; }

  bool ReadAt(uint64_t offset, size_t size, std::vector<uint8_t>* out) {
    out->clear();
    if (size == 0) return true;
    if (offset > size_ || (uint64_t)size > size_ - offset) return false;
    if (offset > (uint64_t)0x7FFFFFFFFFFFFFFFull) return false;
    LARGE_INTEGER pos;
    pos.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(h_, pos, nullptr, FILE_BEGIN)) return false;
    out->resize(size);
    size_t done = 0;
    while (done < size) {
      DWORD chunk = (DWORD)std::min<size_t>(size - done, 1u << 24);
      DWORD read = 0;
      if (!ReadFile(h_, out->data() + done, chunk, &read, nullptr) ||
          read == 0) {
        out->clear();
        return false;
      }
      done += read;
    }
    return true;
  }

 private:
  std::wstring path_;
  HANDLE h_ = INVALID_HANDLE_VALUE;
  uint64_t size_ = 0;
};

struct RawEntry {
  uint16_t tag = 0;
  uint16_t type = 0;
  uint32_t count = 0;
  std::vector<uint8_t> data;  // exactly count * TypeSize(type) bytes
};

struct OutEntry {
  uint16_t tag = 0;
  uint16_t type = 0;
  uint32_t count = 0;
  std::vector<uint8_t> data;
  uint32_t data_offset = 0;
};

// Classic TIFF field types plus type 13 (IFD), which some writers use.
size_t TypeSize(uint16_t type) {
  switch (type) {
    case 1:   // BYTE
    case 2:   // ASCII
    case 6:   // SBYTE
    case 7:   // UNDEFINED
      return 1;
    case 3:   // SHORT
    case 8:   // SSHORT
      return 2;
    case 4:   // LONG
    case 9:   // SLONG
    case 11:  // FLOAT
    case 13:  // IFD
      return 4;
    case 5:   // RATIONAL
    case 10:  // SRATIONAL
    case 12:  // DOUBLE
      return 8;
    default:
      return 0;
  }
}

void AddWarning(std::vector<std::string>* warnings, const std::string& text) {
  if (warnings) warnings->push_back(text);
}

// Parses one IFD with full bounds checking. Invalid non-critical entries are
// skipped with a warning; an unreadable IFD table returns false.
bool ReadIfd(TiffFile* file, bool little_endian, uint64_t offset,
             const char* /*context*/, std::vector<RawEntry>* entries,
             size_t* total_entries, std::vector<std::string>* warnings) {
  entries->clear();
  if (offset < 8 || offset > file->size() || file->size() - offset < 2)
    return false;
  std::vector<uint8_t> count_buf;
  if (!file->ReadAt(offset, 2, &count_buf)) return false;
  const uint32_t count = Read16(count_buf.data(), little_endian);
  // A zero-entry IFD is structurally possible; keep it empty.
  if (count > kMaxIfdEntries) return false;
  if (*total_entries + count > kMaxTotalEntries) return false;
  *total_entries += count;
  if (count == 0) return true;

  const uint64_t table_bytes = (uint64_t)count * 12 + 4;
  if (table_bytes > kMaxExifBytes) return false;
  std::vector<uint8_t> table;
  if (!file->ReadAt(offset + 2, (size_t)table_bytes, &table)) return false;

  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* e = table.data() + (size_t)i * 12;
    RawEntry entry;
    entry.tag = Read16(e, little_endian);
    entry.type = Read16(e + 2, little_endian);
    entry.count = Read32(e + 4, little_endian);
    const size_t ts = TypeSize(entry.type);
    if (ts == 0 || entry.count == 0) {
      char buf[128];
      std::snprintf(buf, sizeof(buf),
                 "TIFF EXIF tag %u was skipped because its type or count is "
                 "unsupported",
                 (unsigned)entry.tag);
      AddWarning(warnings, buf);
      continue;
    }
    const uint64_t bytes = (uint64_t)entry.count * ts;
    if (bytes > kMaxEntryBytes) {
      char buf[128];
      std::snprintf(buf, sizeof(buf),
                 "TIFF EXIF tag %u was skipped because its value is too large",
                 (unsigned)entry.tag);
      AddWarning(warnings, buf);
      continue;
    }
    const uint32_t inline_or_offset = Read32(e + 8, little_endian);
    if (bytes <= 4) {
      entry.data.assign(e + 8, e + 8 + (size_t)bytes);
    } else {
      std::vector<uint8_t> value;
      if (!file->ReadAt(inline_or_offset, (size_t)bytes, &value)) {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
                   "TIFF EXIF tag %u was skipped because its value is out of "
                   "bounds",
                   (unsigned)entry.tag);
        AddWarning(warnings, buf);
        continue;
      }
      entry.data = std::move(value);
    }
    entries->push_back(std::move(entry));
  }
  return true;
}

const RawEntry* FindRaw(const std::vector<RawEntry>& entries, uint16_t tag) {
  for (const RawEntry& e : entries) {
    if (e.tag == tag) return &e;
  }
  return nullptr;
}

// Tags that describe the TIFF image payload or are carried separately in their
// own containers. They must not be copied into an EXIF APP1 payload.
bool IsExcludedIfd0Tag(uint16_t tag) {
  switch (tag) {
    case 254:    // NewSubfileType
    case 255:    // SubfileType
    case 256:    // ImageWidth
    case 257:    // ImageLength
    case 258:    // BitsPerSample
    case 259:    // Compression
    case 262:    // PhotometricInterpretation
    case 263:    // Threshholding
    case 264:    // CellWidth
    case 265:    // CellLength
    case 266:    // FillOrder
    case 273:    // StripOffsets
    case 277:    // SamplesPerPixel
    case 278:    // RowsPerStrip
    case 279:    // StripByteCounts
    case 280:    // MinSampleValue
    case 281:    // MaxSampleValue
    case 284:    // PlanarConfiguration
    case 288:    // FreeOffsets
    case 289:    // FreeByteCounts
    case 290:    // GrayResponseUnit
    case 291:    // GrayResponseCurve
    case 292:    // T4Options
    case 293:    // T6Options
    case 317:    // Predictor
    case 320:    // ColorMap
    case 322:    // TileWidth
    case 323:    // TileLength
    case 324:    // TileOffsets
    case 325:    // TileByteCounts
    case 330:    // SubIFDs
    case 338:    // ExtraSamples
    case 339:    // SampleFormat
    case 340:    // SMinSampleValue
    case 341:    // SMaxSampleValue
    case 347:    // JPEGTables
    case 513:    // JPEGInterchangeFormat
    case 514:    // JPEGInterchangeFormatLength
    case 515:    // JPEGRestartInterval
    case 517:    // JPEGLosslessPredictors
    case 518:    // JPEGPointTransforms
    case 519:    // JPEGQTables
    case 520:    // JPEGDCTables
    case 521:    // JPEGACTables
    case 530:    // YCbCrSubSampling
    case 700:    // XMP (extracted separately)
    case 33723:  // IPTC-NAA (out of scope)
    case 34377:  // Photoshop image resources (out of scope)
    case 34665:  // ExifIFD pointer (rebuilt)
    case 34675:  // ICC profile (extracted separately)
    case 34853:  // GPS IFD pointer (rebuilt)
    case 37724:  // ImageSourceData (Photoshop)
    case 33550:  // ModelPixelScale (GeoTIFF)
    case 33922:  // ModelTiepoint (GeoTIFF)
    case 34264:  // ModelTransformation (GeoTIFF)
    case 34735:  // GeoKeyDirectory (GeoTIFF)
    case 34736:  // GeoDoubleParams (GeoTIFF)
    case 34737:  // GeoAsciiParams (GeoTIFF)
    case 42112:  // GDAL_METADATA
    case 42113:  // GDAL_NODATA
      return true;
    default:
      return false;
  }
}

void DedupeKeepFirst(std::vector<RawEntry>* entries) {
  std::vector<RawEntry> unique;
  unique.reserve(entries->size());
  for (RawEntry& e : *entries) {
    bool seen = false;
    for (const RawEntry& u : unique) {
      if (u.tag == e.tag) {
        seen = true;
        break;
      }
    }
    if (!seen) unique.push_back(std::move(e));
  }
  *entries = std::move(unique);
}

std::vector<OutEntry> ToOutEntries(const std::vector<RawEntry>& raw,
                                   bool skip_exif_pointer = false) {
  std::vector<OutEntry> out;
  out.reserve(raw.size());
  for (const RawEntry& e : raw) {
    if (skip_exif_pointer && e.tag == 40965) continue;
    OutEntry o;
    o.tag = e.tag;
    o.type = e.type;
    o.count = e.count;
    o.data = e.data;
    out.push_back(std::move(o));
  }
  return out;
}

OutEntry MakePointer(uint16_t tag, bool little_endian) {
  OutEntry e;
  e.tag = tag;
  e.type = 4;  // LONG
  e.count = 1;
  e.data.assign(4, 0);
  (void)little_endian;
  return e;
}

void SortByTag(std::vector<OutEntry>* entries) {
  std::sort(entries->begin(), entries->end(),
            [](const OutEntry& a, const OutEntry& b) { return a.tag < b.tag; });
}

const OutEntry* FindOut(const std::vector<OutEntry>& entries, uint16_t tag) {
  for (const OutEntry& e : entries) {
    if (e.tag == tag) return &e;
  }
  return nullptr;
}

uint32_t TableSize(const std::vector<OutEntry>& entries) {
  return 2 + 12 * (uint32_t)entries.size() + 4;
}

uint32_t Align4(uint32_t v) { return (v + 3u) & ~3u; }

// Serializes a compact classic TIFF EXIF payload with IFD0 at offset 8.
// Returns false when the serialized TIFF would exceed `limit_tiff_bytes`.
bool BuildCompactTiff(bool little_endian, std::vector<OutEntry> ifd0,
                      std::vector<OutEntry> exif, std::vector<OutEntry> gps,
                      std::vector<OutEntry> interop, uint32_t limit_tiff_bytes,
                      std::vector<uint8_t>* out_tiff) {
  out_tiff->clear();
  if (exif.empty() && gps.empty() && interop.empty() && ifd0.empty())
    return false;
  // Interop lives under ExifIFD, so add its pointer before deciding whether
  // IFD0 needs an ExifIFD pointer (the ExifIFD may contain only this pointer).
  if (!interop.empty()) exif.push_back(MakePointer(40965, little_endian));
  if (!exif.empty()) ifd0.push_back(MakePointer(34665, little_endian));
  if (!gps.empty()) ifd0.push_back(MakePointer(34853, little_endian));
  SortByTag(&ifd0);
  SortByTag(&exif);
  SortByTag(&gps);
  SortByTag(&interop);

  const uint32_t ifd0_off = 8;
  uint32_t next_off = ifd0_off + TableSize(ifd0);
  const uint32_t exif_off = exif.empty() ? 0 : next_off;
  if (!exif.empty()) next_off += TableSize(exif);
  const uint32_t gps_off = gps.empty() ? 0 : next_off;
  if (!gps.empty()) next_off += TableSize(gps);
  const uint32_t interop_off = interop.empty() ? 0 : next_off;
  if (!interop.empty()) next_off += TableSize(interop);
  uint32_t data_off = Align4(next_off);

  auto patch_pointer = [&](std::vector<OutEntry>* entries, uint16_t tag,
                           uint32_t value) {
    for (OutEntry& e : *entries) {
      if (e.tag == tag && e.type == 4 && e.count == 1 && e.data.size() == 4)
        Write32(e.data.data(), value, little_endian);
    }
  };
  patch_pointer(&ifd0, 34665, exif_off);
  patch_pointer(&ifd0, 34853, gps_off);
  patch_pointer(&exif, 40965, interop_off);

  auto layout = [&](std::vector<OutEntry>* entries) -> bool {
    for (OutEntry& e : *entries) {
      if (e.data.size() <= 4) continue;
      const uint32_t aligned = Align4(data_off);
      if (aligned < data_off || aligned > limit_tiff_bytes) return false;
      if (e.data.size() > (uint64_t)limit_tiff_bytes - aligned) return false;
      e.data_offset = aligned;
      data_off = aligned + (uint32_t)e.data.size();
    }
    return true;
  };
  if (!layout(&ifd0) || !layout(&exif) || !layout(&gps) || !layout(&interop))
    return false;
  if (data_off > limit_tiff_bytes) return false;

  std::vector<uint8_t> tiff(data_off, 0);
  tiff[0] = little_endian ? 'I' : 'M';
  tiff[1] = little_endian ? 'I' : 'M';
  Write16(tiff.data() + 2, 42, little_endian);
  Write32(tiff.data() + 4, ifd0_off, little_endian);

  auto write_ifd = [&](uint32_t offset, const std::vector<OutEntry>& entries) {
    if (offset == 0) return;
    uint8_t* p = tiff.data() + offset;
    Write16(p, (uint16_t)entries.size(), little_endian);
    p += 2;
    for (const OutEntry& e : entries) {
      Write16(p, e.tag, little_endian);
      Write16(p + 2, e.type, little_endian);
      Write32(p + 4, e.count, little_endian);
      if (e.data.size() <= 4) {
        std::memset(p + 8, 0, 4);
        if (!e.data.empty()) std::memcpy(p + 8, e.data.data(), e.data.size());
      } else {
        Write32(p + 8, e.data_offset, little_endian);
        std::memcpy(tiff.data() + e.data_offset, e.data.data(), e.data.size());
      }
      p += 12;
    }
    Write32(p, 0, little_endian);  // next IFD: no thumbnail
  };
  write_ifd(ifd0_off, ifd0);
  write_ifd(exif_off, exif);
  write_ifd(gps_off, gps);
  write_ifd(interop_off, interop);
  *out_tiff = std::move(tiff);
  return true;
}

struct DropItem {
  uint16_t tag;
  const char* name;
};

const DropItem kDropOrder[] = {
    {37500, "MakerNote"},
    {37510, "UserComment"},
    {41995, "DeviceSettingDescription"},
    {34856, "OECF"},
    {41484, "SpatialFrequencyResponse"},
};

bool RemoveEntry(std::vector<OutEntry>* entries, uint16_t tag) {
  for (auto it = entries->begin(); it != entries->end(); ++it) {
    if (it->tag == tag) {
      entries->erase(it);
      return true;
    }
  }
  return false;
}

}  // namespace

TiffExifStatus ExtractExifFromTiffFile(const std::wstring& path,
                                       size_t max_bytes,
                                       std::vector<uint8_t>* exif,
                                       std::vector<std::string>* warnings) {
  exif->clear();
  if (max_bytes == 0 || max_bytes > kMaxExifBytes) max_bytes = kMaxExifBytes;

  TiffFile file(path);
  if (!file.Open()) return TiffExifStatus::kMalformed;
  std::vector<uint8_t> header;
  if (!file.ReadAt(0, 8, &header)) return TiffExifStatus::kMalformed;
  bool little_endian = false;
  if (header[0] == 'I' && header[1] == 'I') {
    little_endian = true;
  } else if (header[0] == 'M' && header[1] == 'M') {
    little_endian = false;
  } else {
    return TiffExifStatus::kMalformed;
  }
  const uint16_t magic = Read16(header.data() + 2, little_endian);
  if (magic == 43) return TiffExifStatus::kUnsupported;  // BigTIFF
  if (magic != 42) return TiffExifStatus::kMalformed;
  const uint32_t ifd0_offset = Read32(header.data() + 4, little_endian);
  if (ifd0_offset < 8) return TiffExifStatus::kMalformed;

  size_t total_entries = 0;
  std::vector<RawEntry> ifd0, exif_ifd, gps, interop;
  if (!ReadIfd(&file, little_endian, ifd0_offset, "IFD0", &ifd0,
               &total_entries, warnings)) {
    return TiffExifStatus::kMalformed;
  }

  auto read_nested = [&](const std::vector<RawEntry>& parent, uint16_t tag,
                         std::vector<RawEntry>* out) -> bool {
    const RawEntry* ptr = FindRaw(parent, tag);
    if (!ptr) return true;
    if (ptr->data.size() != 4) return false;
    const uint32_t offset = Read32(ptr->data.data(), little_endian);
    if (offset == 0) return true;
    return ReadIfd(&file, little_endian, offset, "nested IFD", out,
                   &total_entries, warnings);
  };
  if (!read_nested(ifd0, 34665, &exif_ifd)) return TiffExifStatus::kMalformed;
  if (!read_nested(ifd0, 34853, &gps)) return TiffExifStatus::kMalformed;
  if (!exif_ifd.empty() && !read_nested(exif_ifd, 40965, &interop))
    return TiffExifStatus::kMalformed;

  std::vector<RawEntry> kept_ifd0;
  for (const RawEntry& e : ifd0) {
    if (!IsExcludedIfd0Tag(e.tag)) kept_ifd0.push_back(e);
  }
  DedupeKeepFirst(&kept_ifd0);
  DedupeKeepFirst(&exif_ifd);
  DedupeKeepFirst(&gps);
  DedupeKeepFirst(&interop);

  std::vector<OutEntry> out_ifd0 = ToOutEntries(kept_ifd0);
  std::vector<OutEntry> out_exif = ToOutEntries(exif_ifd, true);
  std::vector<OutEntry> out_gps = ToOutEntries(gps);
  std::vector<OutEntry> out_interop = ToOutEntries(interop);
  if (out_ifd0.empty() && out_exif.empty() && out_gps.empty() &&
      out_interop.empty()) {
    return TiffExifStatus::kNone;
  }

  const uint32_t limit_tiff =
      max_bytes > 6 ? (uint32_t)(max_bytes - 6) : 0;
  while (true) {
    std::vector<uint8_t> tiff;
    if (limit_tiff > 0 &&
        BuildCompactTiff(little_endian, out_ifd0, out_exif, out_gps,
                         out_interop, limit_tiff, &tiff)) {
      exif->clear();
      exif->reserve(6 + tiff.size());
      exif->insert(exif->end(), {'E', 'x', 'i', 'f', 0, 0});
      exif->insert(exif->end(), tiff.begin(), tiff.end());
      if (!IsValidExifPayload(*exif)) {
        exif->clear();
        return TiffExifStatus::kMalformed;
      }
      return TiffExifStatus::kOk;
    }
    bool dropped = false;
    for (const DropItem& item : kDropOrder) {
      if (RemoveEntry(&out_exif, item.tag)) {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                   "%s was omitted because EXIF exceeds the %zu-byte limit",
                   item.name, max_bytes);
        AddWarning(warnings, buf);
        dropped = true;
        break;
      }
    }
    if (!dropped) {
      char buf[128];
      std::snprintf(buf, sizeof(buf),
                 "EXIF metadata exceeds the %zu-byte limit; EXIF was skipped",
                 max_bytes);
      AddWarning(warnings, buf);
      exif->clear();
      return TiffExifStatus::kTooLarge;
    }
  }
}

}  // namespace pl
