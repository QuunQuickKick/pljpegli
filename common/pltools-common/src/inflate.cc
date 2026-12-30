// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Minimal zlib-wrapped DEFLATE decoder (RFC 1950 / RFC 1951) for compressed
// PNG iTXt metadata. It intentionally supports decompression only, bounds the
// output size, and validates the Adler-32 checksum.
#include "inflate.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace pl {
namespace internal {
namespace {

class BitReader {
 public:
  BitReader(const uint8_t* data, size_t size) : data_(data), size_(size) {}

  void Fill(int n) {
    while (bit_count_ < n && next_ < size_) {
      bits_ |= (uint32_t)data_[next_++] << bit_count_;
      bit_count_ += 8;
    }
  }

  void Peek(int n, uint32_t* out) {
    Fill(n);
    *out = bits_ & ((1u << n) - 1u);
  }

  bool Read(int n, uint32_t* out) {
    if (n == 0) {
      *out = 0;
      return true;
    }
    if (!Ensure(n)) return false;
    *out = bits_ & ((1u << n) - 1u);
    bits_ >>= n;
    bit_count_ -= n;
    return true;
  }

  bool Drop(int n) {
    if (bit_count_ < n) return false;
    bits_ >>= n;
    bit_count_ -= n;
    return true;
  }

  // Discards the remaining bits of the current byte after a stored block
  // header. Huffman decoding may have prefetched whole bytes into the bit
  // buffer, so rewind them before returning to byte-aligned input.
  void AlignToByte() {
    const int pad = bit_count_ & 7;
    if (pad) {
      bits_ >>= pad;
      bit_count_ -= pad;
    }
    const size_t whole_bytes = (size_t)(bit_count_ / 8);
    if (whole_bytes <= next_) next_ -= whole_bytes;
    bits_ = 0;
    bit_count_ = 0;
  }

  bool ReadRawU16(uint16_t* value) {
    if (size_ - next_ < 2) return false;
    *value = (uint16_t)(data_[next_] | ((uint16_t)data_[next_ + 1] << 8));
    next_ += 2;
    return true;
  }

  bool ReadRaw(uint8_t* dst, size_t n) {
    if (n > size_ - next_) return false;
    std::memcpy(dst, data_ + next_, n);
    next_ += n;
    return true;
  }

  size_t BitsConsumed() const {
    return next_ * 8 - (size_t)bit_count_;
  }

 private:
  bool Ensure(int n) {
    if (bit_count_ >= n) return true;
    Fill(n);
    return bit_count_ >= n;
  }

  const uint8_t* data_;
  size_t size_;
  size_t next_ = 0;
  uint32_t bits_ = 0;
  int bit_count_ = 0;
};

constexpr int kMaxHuffmanBits = 15;

struct HuffTable {
  int max_bits = 0;
  std::vector<int16_t> table;  // (symbol << 4) | code_length, -1 = invalid
};

// Builds a lookup table indexed by the next `max_bits` LSB-first stream bits.
bool BuildHuffman(const int* lengths, int count, int max_allowed,
                  HuffTable* out) {
  int max_bits = 0;
  for (int i = 0; i < count; ++i) {
    if (lengths[i] < 0 || lengths[i] > max_allowed) return false;
    max_bits = std::max(max_bits, lengths[i]);
  }
  out->max_bits = max_bits;
  out->table.clear();
  if (max_bits == 0) return true;

  int bl_count[kMaxHuffmanBits + 1] = {0};
  for (int i = 0; i < count; ++i) {
    if (lengths[i] > 0) ++bl_count[lengths[i]];
  }
  int left = 1;
  for (int bits = 1; bits <= max_bits; ++bits) {
    left <<= 1;
    left -= bl_count[bits];
    if (left < 0) return false;  // over-subscribed
  }

  int next_code[kMaxHuffmanBits + 1] = {0};
  int code = 0;
  for (int bits = 1; bits <= max_bits; ++bits) {
    code = (code + bl_count[bits - 1]) << 1;
    next_code[bits] = code;
  }

  const int table_size = 1 << max_bits;
  out->table.assign((size_t)table_size, (int16_t)-1);
  for (int sym = 0; sym < count; ++sym) {
    const int len = lengths[sym];
    if (len == 0) continue;
    const int c = next_code[len]++;
    int rev = 0;
    for (int i = 0; i < len; ++i) rev = (rev << 1) | ((c >> i) & 1);
    const int16_t value = (int16_t)((sym << 4) | len);
    for (int idx = rev; idx < table_size; idx += (1 << len))
      out->table[(size_t)idx] = value;
  }
  return true;
}

bool DecodeSymbol(BitReader* br, const HuffTable& h, int* symbol) {
  if (h.table.empty()) return false;
  uint32_t peek = 0;
  br->Peek(h.max_bits, &peek);
  const int16_t entry = h.table[peek];
  if (entry < 0) return false;
  const int len = entry & 15;
  if (!br->Drop(len)) return false;
  *symbol = entry >> 4;
  return true;
}

uint32_t Adler32(const std::vector<uint8_t>& data) {
  uint32_t a = 1;
  uint32_t b = 0;
  for (uint8_t c : data) {
    a += c;
    if (a >= 65521u) a -= 65521u;
    b += a;
    if (b >= 65521u) b -= 65521u;
  }
  return (b << 16) | a;
}

uint32_t ReadBe32(const uint8_t* p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

bool BuildFixedTables(HuffTable* lit, HuffTable* dist) {
  int lit_len[288];
  for (int i = 0; i <= 143; ++i) lit_len[i] = 8;
  for (int i = 144; i <= 255; ++i) lit_len[i] = 9;
  for (int i = 256; i <= 279; ++i) lit_len[i] = 7;
  for (int i = 280; i <= 287; ++i) lit_len[i] = 8;
  int dist_len[32];
  for (int i = 0; i < 32; ++i) dist_len[i] = 5;
  return BuildHuffman(lit_len, 288, kMaxHuffmanBits, lit) &&
         BuildHuffman(dist_len, 32, kMaxHuffmanBits, dist);
}

bool BuildDynamicTables(BitReader* br, HuffTable* lit, HuffTable* dist) {
  uint32_t hlit_raw = 0, hdist_raw = 0, hclen_raw = 0;
  if (!br->Read(5, &hlit_raw) || !br->Read(5, &hdist_raw) ||
      !br->Read(4, &hclen_raw)) {
    return false;
  }
  const int hlit = (int)hlit_raw + 257;
  const int hdist = (int)hdist_raw + 1;
  const int hclen = (int)hclen_raw + 4;
  if (hlit > 286 || hdist > 32) return false;

  static const int kCodeLengthOrder[19] = {
      16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
  int cl_lengths[19] = {0};
  for (int i = 0; i < hclen; ++i) {
    uint32_t v = 0;
    if (!br->Read(3, &v)) return false;
    cl_lengths[kCodeLengthOrder[i]] = (int)v;
  }
  HuffTable cl;
  if (!BuildHuffman(cl_lengths, 19, 7, &cl)) return false;
  if (cl.table.empty()) return false;

  const int total = hlit + hdist;
  std::vector<int> lengths((size_t)total, 0);
  int i = 0;
  int prev = 0;
  while (i < total) {
    int sym = 0;
    if (!DecodeSymbol(br, cl, &sym)) return false;
    if (sym <= 15) {
      lengths[(size_t)i++] = sym;
      prev = sym;
    } else if (sym == 16) {
      if (i == 0) return false;
      uint32_t extra = 0;
      if (!br->Read(2, &extra)) return false;
      const int rep = 3 + (int)extra;
      if (i + rep > total) return false;
      for (int k = 0; k < rep; ++k) lengths[(size_t)i++] = prev;
    } else if (sym == 17) {
      uint32_t extra = 0;
      if (!br->Read(3, &extra)) return false;
      const int rep = 3 + (int)extra;
      if (i + rep > total) return false;
      for (int k = 0; k < rep; ++k) lengths[(size_t)i++] = 0;
    } else if (sym == 18) {
      uint32_t extra = 0;
      if (!br->Read(7, &extra)) return false;
      const int rep = 11 + (int)extra;
      if (i + rep > total) return false;
      for (int k = 0; k < rep; ++k) lengths[(size_t)i++] = 0;
    } else {
      return false;
    }
  }
  if (lengths[256] == 0) return false;  // end-of-block symbol is required
  return BuildHuffman(lengths.data(), hlit, kMaxHuffmanBits, lit) &&
         BuildHuffman(lengths.data() + hlit, hdist, kMaxHuffmanBits, dist);
}

const uint16_t kLenBase[29] = {
    3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
    31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                               2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t kDistBase[30] = {
    1,    2,    3,    4,    5,    7,     9,     13,    17,    25,
    33,   49,   65,   97,   129,  193,   257,   385,   513,   769,
    1025, 1537, 2049, 3073, 4097, 6145,  8193,  12289, 16385, 24577};
const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3,  3,  4,  4,  5, 5, 6,
                                6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13,
                                13};

ZlibStatus InflateBlockHuffman(BitReader* br, const HuffTable& lit,
                               const HuffTable& dist, size_t max_output,
                               std::vector<uint8_t>* out) {
  while (true) {
    int sym = 0;
    if (!DecodeSymbol(br, lit, &sym)) return ZlibStatus::kMalformed;
    if (sym < 256) {
      if (out->size() >= max_output) return ZlibStatus::kTooLarge;
      out->push_back((uint8_t)sym);
      continue;
    }
    if (sym == 256) return ZlibStatus::kOk;
    if (sym < 257 || sym > 285) return ZlibStatus::kMalformed;
    const int li = sym - 257;
    uint32_t extra = 0;
    if (kLenExtra[li] && !br->Read(kLenExtra[li], &extra))
      return ZlibStatus::kMalformed;
    const size_t length = (size_t)kLenBase[li] + extra;

    int dsym = 0;
    if (!DecodeSymbol(br, dist, &dsym)) return ZlibStatus::kMalformed;
    if (dsym < 0 || dsym > 29) return ZlibStatus::kMalformed;
    extra = 0;
    if (kDistExtra[dsym] && !br->Read(kDistExtra[dsym], &extra))
      return ZlibStatus::kMalformed;
    const size_t distance = (size_t)kDistBase[dsym] + extra;
    if (distance == 0 || distance > out->size())
      return ZlibStatus::kMalformed;
    if (length > max_output - out->size()) return ZlibStatus::kTooLarge;
    for (size_t i = 0; i < length; ++i) {
      const uint8_t b = (*out)[out->size() - distance];
      out->push_back(b);
    }
  }
}

}  // namespace

ZlibStatus InflateZlib(const uint8_t* data, size_t size, size_t max_output,
                       std::vector<uint8_t>* out) {
  out->clear();
  if (!data || size < 6) return ZlibStatus::kMalformed;  // header + adler32
  const uint8_t cmf = data[0];
  const uint8_t flg = data[1];
  if ((cmf & 0x0F) != 8 || (cmf >> 4) > 7) return ZlibStatus::kMalformed;
  if ((((uint32_t)cmf << 8) | flg) % 31 != 0) return ZlibStatus::kMalformed;
  if (flg & 0x20) return ZlibStatus::kMalformed;  // preset dictionary

  BitReader br(data + 2, size - 2);
  bool final_block = false;
  while (!final_block) {
    uint32_t bfinal = 0, btype = 0;
    if (!br.Read(1, &bfinal) || !br.Read(2, &btype))
      return ZlibStatus::kMalformed;
    final_block = (bfinal != 0);
    if (btype == 0) {
      br.AlignToByte();
      uint16_t len = 0, nlen = 0;
      if (!br.ReadRawU16(&len) || !br.ReadRawU16(&nlen))
        return ZlibStatus::kMalformed;
      if ((uint16_t)(len ^ 0xFFFFu) != nlen) return ZlibStatus::kMalformed;
      if ((size_t)len > max_output - out->size())
        return ZlibStatus::kTooLarge;
      const size_t old = out->size();
      out->resize(old + (size_t)len);
      if (!br.ReadRaw(out->data() + old, (size_t)len))
        return ZlibStatus::kMalformed;
    } else if (btype == 1 || btype == 2) {
      HuffTable lit, dist;
      bool built = false;
      if (btype == 1) {
        built = BuildFixedTables(&lit, &dist);
      } else {
        built = BuildDynamicTables(&br, &lit, &dist);
      }
      if (!built) return ZlibStatus::kMalformed;
      const ZlibStatus st =
          InflateBlockHuffman(&br, lit, dist, max_output, out);
      if (st != ZlibStatus::kOk) return st;
    } else {
      return ZlibStatus::kMalformed;
    }
  }

  const size_t consumed = br.BitsConsumed();
  const size_t adler_off = (consumed + 7) / 8;
  if (adler_off > size - 2 || size - 2 - adler_off < 4)
    return ZlibStatus::kMalformed;
  const uint32_t expected = ReadBe32(data + 2 + adler_off);
  if (Adler32(*out) != expected) return ZlibStatus::kMalformed;
  return ZlibStatus::kOk;
}

}  // namespace internal
}  // namespace pl
