// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// EXIF / XMP metadata extraction (JPEG APP1, PNG eXIf/iTXt) and TIFF -> EXIF
// APP1 rebuilding from WIC metadata.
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

struct JpegMarkerPresence {
  bool exif = false;
  bool xmp = false;
  bool icc = false;
};

// Single-pass extraction of EXIF (APP1 "Exif\0\0") and standard XMP (APP1
// "http://ns.adobe.com/xap/1.0/\0") from a JPEG file. `exif` receives the
// full APP1 payload including the "Exif\0\0" prefix; `xmp` receives the raw
// XMP packet bytes. Extended XMP segments are detected and reported through
// `warnings` but their payload is not kept.
void ExtractMetadataFromJpegFile(const std::wstring& path,
                                 std::vector<uint8_t>* exif,
                                 std::vector<uint8_t>* xmp,
                                 std::vector<std::string>* warnings);

// Single-pass extraction of EXIF (eXIf chunk) and XMP (uncompressed iTXt
// chunk with keyword "XML:com.adobe.xmp") from a PNG file. `exif` receives an
// APP1 payload ("Exif\0\0" + TIFF). Compressed or oversized XMP is skipped
// and reported through `warnings`.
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
