// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// EXIF / XMP metadata extraction (JPEG APP1, PNG eXIf/iTXt), direct classic
// TIFF extraction, and TIFF -> EXIF APP1 rebuilding from WIC metadata.
#pragma once

#include <windows.h>
#include <wincodec.h>

#include <cstdint>
#include <string>
#include <vector>

namespace pl {

enum class XmpStatus {
  kNone,      // no XMP metadata present
  kOk,        // XMP stored in *out
  kTooLarge,  // XMP present but larger than kMaxXmpBytes
};

// Safety upper bound for an EXIF payload in formats without the JPEG APP1
// segment limit. Larger payloads are trimmed or skipped with a warning.
constexpr size_t kMaxExifBytes = 16u << 20;  // 16 MiB

// Maximum JPEG APP1 payload (including the "Exif\0\0" prefix).
constexpr size_t kMaxJpegExifBytes = 65533;

enum class TiffExifStatus {
  kNone,         // no EXIF metadata present
  kOk,           // EXIF stored in *out
  kUnsupported,  // BigTIFF or otherwise unsupported structure (use WIC)
  kMalformed,    // invalid structure (caller may fall back to WIC)
  kTooLarge,     // larger than max_bytes even after trimming
};

// Extracts EXIF metadata directly from a classic TIFF file and returns a
// complete APP1 payload ("Exif\0\0" + TIFF) in *out. Unlike BuildExifFromWic,
// this keeps IFD0 tags, ExifIFD/GPS/Interop tags and the MakerNote blob
// byte-for-byte. Image structure tags and the IFD1 thumbnail are omitted.
// `max_bytes` is the total payload budget (including the "Exif\0\0" prefix),
// clamped to kMaxExifBytes. When the payload is too large, bulky tags are
// dropped in a fixed order and reported through `warnings`.
TiffExifStatus ExtractExifFromTiffFile(const std::wstring& path,
                                       size_t max_bytes,
                                       std::vector<uint8_t>* exif,
                                       std::vector<std::string>* warnings);

struct JpegMarkerPresence {
  bool exif = false;
  bool xmp = false;
  bool icc = false;
};

// Removes whitespace padding immediately before the trailing
// "<?xpacket end...?>" processing instruction when needed so that the packet
// fits within `max_bytes`. The XMP content itself is never changed. Returns
// true when the packet fits. Packets without a begin/end wrapper or without
// enough padding are left unchanged and return false.
bool FitXmpPacketByTrimmingPadding(std::vector<uint8_t>* xmp,
                                   size_t max_bytes);

// Single-pass extraction of EXIF (APP1 "Exif\0\0") and standard XMP (APP1
// "http://ns.adobe.com/xap/1.0/\0") from a JPEG file. `exif` receives the
// full APP1 payload including the "Exif\0\0" prefix; `xmp` receives the raw
// XMP packet bytes. Extended XMP segments are detected and reported through
// `warnings` when `extended_xmp` is null. When `extended_xmp` is non-null and
// a standard XMP packet is present, it receives the raw APP1 payloads of the
// Extended XMP segments in offset order after validating their GUID, length,
// offset coverage and the standard packet's HasExtendedXMP property (for
// byte-preserving JPEG-to-JPEG passthrough).
void ExtractMetadataFromJpegFile(
    const std::wstring& path, std::vector<uint8_t>* exif,
    std::vector<uint8_t>* xmp, std::vector<std::string>* warnings,
    std::vector<std::vector<uint8_t>>* extended_xmp = nullptr);

// Single-pass extraction of EXIF (eXIf chunk) and XMP (iTXt, tEXt or zTXt
// chunk with keyword "XML:com.adobe.xmp") from a PNG file. `exif` receives an
// APP1 payload ("Exif\0\0" + TIFF). zlib-compressed XMP is inflated; corrupt
// or oversized XMP is skipped and reported through `warnings`.
void ExtractMetadataFromPngFile(const std::wstring& path,
                                std::vector<uint8_t>* exif,
                                std::vector<uint8_t>* xmp,
                                std::vector<std::string>* warnings);

// Reads XMP from the TIFF tag 700 exposed by WIC ("/ifd/{ushort=700}").
XmpStatus ExtractXmpFromTiffWic(IWICMetadataQueryReader* root,
                                std::vector<uint8_t>* out);

// Fallback for classic (non-BigTIFF) TIFF files: reads tag 700 directly from
// IFD0. BigTIFF files are left to the WIC path above.
XmpStatus ExtractXmpFromTiffFile(const std::wstring& path,
                                 std::vector<uint8_t>* out);

// Reports which metadata marker types appear in a JPEG bitstream (used for
// accurate logging on the lossless JPEG transcoding path).
JpegMarkerPresence ScanJpegMarkers(const std::vector<uint8_t>& jpeg);

// Builds an APP1 payload ("Exif\0\0" + TIFF/EXIF) from the metadata of a TIFF
// frame exposed by WIC. Returns false if nothing usable was found.
bool BuildExifFromWic(IWICMetadataQueryReader* root,
                      std::vector<uint8_t>* out);

// Validates a classic TIFF/EXIF structure by checking the byte order, magic,
// IFD0 offset and bounds of the IFD0 entry table and the next-IFD pointer.
// It does not validate individual tag payloads.
bool IsValidExifTiff(const uint8_t* tiff, size_t size);

// Same validation for a complete JPEG APP1 payload ("Exif\0\0" + TIFF).
bool IsValidExifPayload(const std::vector<uint8_t>& exif_payload);

// Reads the EXIF Orientation tag (IFD0 tag 274) from an APP1 payload
// ("Exif\0\0" + TIFF). Returns 1 (identity) when absent or malformed.
uint8_t ExifOrientation(const std::vector<uint8_t>& exif_payload);

}  // namespace pl
