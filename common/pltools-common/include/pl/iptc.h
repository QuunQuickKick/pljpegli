// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// IPTC-NAA (IIM) metadata extraction from JPEG Photoshop APP13 segments and
// classic TIFF files, plus Photoshop APP13 payload construction for JPEG.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pl {

// Safety upper bound for extracted IPTC data and Photoshop IRB blocks.
constexpr size_t kMaxIptcBytes = 16u << 20;  // 16 MiB
// Maximum payload of one JPEG APP13 segment.
constexpr size_t kMaxApp13Payload = 65533;

// Extracts the Photoshop IRB 0x0404 (IPTC-NAA) resource from JPEG APP13
// segments. Returns true when an IPTC dataset was found in *iptc.
bool ExtractIptcFromJpegFile(const std::wstring& path,
                             std::vector<uint8_t>* iptc,
                             std::vector<std::string>* warnings = nullptr);

// Extracts IPTC from classic TIFF files: Photoshop image resources (tag 34377)
// are searched first, then the IPTC-NAA tag (33723). BigTIFF is not handled.
bool ExtractIptcFromTiffFile(const std::wstring& path,
                             std::vector<uint8_t>* iptc,
                             std::vector<std::string>* warnings = nullptr);

// Extracts IPTC from a PNG iTXt, tEXt or zTXt "Raw profile type iptc" chunk
// (uncompressed or zlib-compressed hex profile as written by ImageMagick).
bool ExtractIptcFromPngFile(const std::wstring& path,
                            std::vector<uint8_t>* iptc,
                            std::vector<std::string>* warnings = nullptr);

// Builds a JPEG APP13 payload ("Photoshop 3.0\0" + one 8BIM 0x0404 resource)
// containing the raw IPTC dataset. Returns false if empty or too large for a
// single APP13 segment.
bool BuildIptcPhotoshopApp13Payload(const std::vector<uint8_t>& iptc,
                                    std::vector<uint8_t>* payload);

}  // namespace pl
