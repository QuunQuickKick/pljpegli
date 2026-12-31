// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include "encode.h"

#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "lib/jpegli/encode.h"
#include "pl/iptc.h"

namespace pl {
namespace {

struct JpegliErrorMgr {
  jpeg_error_mgr pub;
  jmp_buf env;
  char message[JMSG_LENGTH_MAX];
};

void ErrorExit(j_common_ptr cinfo) {
  JpegliErrorMgr* err = reinterpret_cast<JpegliErrorMgr*>(cinfo->err);
  err->message[0] = '\0';
  if (cinfo->err->format_message) {
    (*cinfo->err->format_message)(cinfo, err->message);
  }
  longjmp(err->env, 1);
}

// Reads the CICP transfer function code from an ICC profile ('cicp' tag),
// mirroring what jpegli's own cjpegli tool does. Returns 2 (unknown) if absent.
int LookupCicpTransferFunction(const std::vector<uint8_t>& icc) {
  const uint8_t kUnknownTf = 2;
  if (icc.size() < 132) return kUnknownTf;
  auto be32 = [](const uint8_t* p) -> uint32_t {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
  };
  uint32_t tag_count = be32(icc.data() + 128);
  if (icc.size() < 132 + 12ull * tag_count) return kUnknownTf;
  for (uint32_t i = 0; i < tag_count; ++i) {
    const uint8_t* e = icc.data() + 132 + 12 * i;
    if (memcmp(e, "cicp", 4) != 0) continue;
    uint32_t offset = be32(e + 4);
    uint32_t size = be32(e + 8);
    if (size < 12 || (uint64_t)offset + 12 > icc.size()) return kUnknownTf;
    const uint8_t* tag = icc.data() + offset;
    if (memcmp(tag, "cicp", 4) != 0) return kUnknownTf;
    return tag[9];
  }
  return kUnknownTf;
}

}  // namespace

bool EncodeJpegli(const DecodedImage& img, const EncodeOptions& opt,
                  std::vector<uint8_t>* out, std::string* err,
                  std::vector<std::string>* warnings) {
  out->clear();
  if (img.width == 0 || img.height == 0 || img.pixels.empty()) {
    *err = "empty image";
    return false;
  }
  if (img.channels != 1 && img.channels != 3) {
    *err = "unsupported channel count";
    return false;
  }
  const size_t bytes_per_sample = img.is_16bit ? 2 : 1;
  const size_t row_bytes =
      (size_t)img.width * img.channels * bytes_per_sample;
  if (img.pixels.size() < row_bytes * img.height) {
    *err = "pixel buffer is smaller than expected";
    return false;
  }

  jpeg_compress_struct cinfo;
  memset(&cinfo, 0, sizeof(cinfo));
  JpegliErrorMgr jerr;
  memset(&jerr, 0, sizeof(jerr));
  cinfo.err = jpegli_std_error(&jerr.pub);
  jerr.pub.error_exit = ErrorExit;

  unsigned char* outbuf = nullptr;
  unsigned long outsize = 0;

  if (setjmp(jerr.env)) {
    *err = jerr.message[0] ? jerr.message : "jpegli encoding failed";
    if (outbuf) free(outbuf);
    jpegli_destroy_compress(&cinfo);
    return false;
  }

  jpegli_create_compress(&cinfo);
  jpegli_mem_dest(&cinfo, &outbuf, &outsize);
  cinfo.image_width = img.width;
  cinfo.image_height = img.height;
  cinfo.input_components = img.channels;
  cinfo.in_color_space = (img.channels == 1) ? JCS_GRAYSCALE : JCS_RGB;

  if (!img.icc.empty()) {
    jpegli_set_cicp_transfer_function(&cinfo,
                                      LookupCicpTransferFunction(img.icc));
  }
  jpegli_set_defaults(&cinfo);

  if (img.channels == 3) {
    int h = 1, v = 1;
    if (opt.chroma == "440") {
      h = 1;
      v = 2;
    } else if (opt.chroma == "422") {
      h = 2;
      v = 1;
    } else if (opt.chroma == "420") {
      h = 2;
      v = 2;
    }
    cinfo.comp_info[0].h_samp_factor = h;
    cinfo.comp_info[0].v_samp_factor = v;
    for (int i = 1; i < cinfo.num_components; ++i) {
      cinfo.comp_info[i].h_samp_factor = 1;
      cinfo.comp_info[i].v_samp_factor = 1;
    }
  }

  jpegli_enable_adaptive_quantization(&cinfo, opt.adaptive_quant ? TRUE : FALSE);
  if (opt.use_quality) {
    jpegli_set_distance(&cinfo, jpegli_quality_to_distance(opt.quality), TRUE);
  } else {
    jpegli_set_distance(&cinfo, opt.distance, TRUE);
  }
  jpegli_set_progressive_level(&cinfo, opt.progressive);
  cinfo.optimize_coding = TRUE;
  jpegli_set_input_format(&cinfo, img.is_16bit ? JPEGLI_TYPE_UINT16
                                               : JPEGLI_TYPE_UINT8,
                          JPEGLI_NATIVE_ENDIAN);
  jpegli_start_compress(&cinfo, TRUE);

  if (opt.keep_icc && img.icc.size() >= 128 && img.icc.size() <= kMaxIccBytes &&
      memcmp(img.icc.data() + 36, "acsp", 4) == 0) {
    jpegli_write_icc_profile(&cinfo, img.icc.data(),
                             (unsigned int)img.icc.size());
  }
  if (opt.keep_xmp && !img.xmp.empty()) {
    if (img.xmp.size() <= kMaxJpegXmpBytes) {
      // APP1 payload: "http://ns.adobe.com/xap/1.0/" including its terminating
      // NUL (29 bytes) followed by the XMP packet. Total <= 65533 bytes.
      static const char kXmpNamespace[] = "http://ns.adobe.com/xap/1.0/";
      std::vector<uint8_t> payload;
      payload.reserve(sizeof(kXmpNamespace) + img.xmp.size());
      payload.insert(payload.end(), kXmpNamespace,
                     kXmpNamespace + sizeof(kXmpNamespace));
      payload.insert(payload.end(), img.xmp.begin(), img.xmp.end());
      jpegli_write_marker(&cinfo, JPEG_APP0 + 1, payload.data(),
                          (unsigned int)payload.size());
      for (const auto& ext : img.xmp_extended) {
        if (!ext.empty() && ext.size() <= 65533) {
          jpegli_write_marker(&cinfo, JPEG_APP0 + 1, ext.data(),
                              (unsigned int)ext.size());
        }
      }
    } else if (warnings) {
      char buf[160];
      snprintf(buf, sizeof(buf),
               "XMP data is too large for a JPEG APP1 segment (%zu bytes, "
               "limit %zu); skipped",
               img.xmp.size(), kMaxJpegXmpBytes);
      warnings->push_back(buf);
    }
  }
  if (opt.keep_exif && img.exif.size() >= 6 && img.exif.size() <= 65533) {
    jpegli_write_marker(&cinfo, JPEG_APP0 + 1, img.exif.data(),
                        (unsigned int)img.exif.size());
  }
  if (opt.keep_iptc && !img.iptc.empty()) {
    std::vector<uint8_t> payload;
    if (BuildIptcPhotoshopApp13Payload(img.iptc, &payload)) {
      jpegli_write_marker(&cinfo, JPEG_APP0 + 13, payload.data(),
                          (unsigned int)payload.size());
    } else if (warnings) {
      warnings->push_back(
          "IPTC data is too large for a JPEG APP13 segment; IPTC was skipped");
    }
  }

  std::vector<JSAMPROW> rows(img.height);
  for (uint32_t y = 0; y < img.height; ++y) {
    rows[y] = const_cast<JSAMPROW>(img.pixels.data() + (size_t)y * row_bytes);
  }
  const JDIMENSION written =
      jpegli_write_scanlines(&cinfo, rows.data(), img.height);
  if (written != img.height) {
    free(outbuf);
    outbuf = nullptr;
    jpegli_destroy_compress(&cinfo);
    *err = "jpegli consumed fewer scanlines than expected";
    return false;
  }
  jpegli_finish_compress(&cinfo);
  if (!outbuf || outsize == 0) {
    if (outbuf) free(outbuf);
    outbuf = nullptr;
    jpegli_destroy_compress(&cinfo);
    *err = "jpegli produced no output";
    return false;
  }
  out->assign(outbuf, outbuf + outsize);
  free(outbuf);
  outbuf = nullptr;
  jpegli_destroy_compress(&cinfo);
  return true;
}

}  // namespace pl
