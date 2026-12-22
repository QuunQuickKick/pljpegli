// EXIF extraction (JPEG APP1 / PNG eXIf) and TIFF -> EXIF APP1 rebuilding
// from WIC metadata.
#pragma once

#include <windows.h>
#include <wincodec.h>

#include <cstdint>
#include <string>
#include <vector>

namespace pl {

// Returns the APP1 payload including the "Exif\0\0" prefix.
bool ExtractExifFromJpegFile(const std::wstring& path,
                             std::vector<uint8_t>* out);
bool ExtractExifFromPngFile(const std::wstring& path,
                            std::vector<uint8_t>* out);

// Builds an APP1 payload ("Exif\0\0" + TIFF/EXIF) from the metadata of a TIFF
// frame exposed by WIC. Returns false if nothing usable was found.
bool BuildExifFromWic(IWICMetadataQueryReader* root,
                      std::vector<uint8_t>* out);

}  // namespace pl
