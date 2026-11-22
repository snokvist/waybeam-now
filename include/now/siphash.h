// SPDX-License-Identifier: GPL-2.0-or-later
// SipHash-2-4 (Aumasson & Bernstein), the control tag's MAC (ARCHITECTURE
// D29, WIRE §4). From waybeam-p2p src/auth.cpp (same author), with update()
// taking whole 8-byte words straight from the input instead of byte by byte.
// Pinned by the 64 reference vectors and a split-input check in
// tests/wire_test.cpp. Pure.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace now {

using Psk = std::array<uint8_t, 16>;

class SipHash24 {
 public:
  explicit SipHash24(const Psk& k) {
    const uint64_t k0 = le64(k.data()), k1 = le64(k.data() + 8);
    v0_ = 0x736f6d6570736575ULL ^ k0;
    v1_ = 0x646f72616e646f6dULL ^ k1;
    v2_ = 0x6c7967656e657261ULL ^ k0;
    v3_ = 0x7465646279746573ULL ^ k1;
  }
  void update(const uint8_t* p, size_t n) {
    total_ += n;
    if (blen_) {  // complete a word left over from the last call
      const size_t take = n < 8 - blen_ ? n : 8 - blen_;
      std::memcpy(buf_ + blen_, p, take);
      blen_ += take;
      p += take;
      n -= take;
      if (blen_ < 8) return;
      compress(le64(buf_));
      blen_ = 0;
    }
    for (; n >= 8; p += 8, n -= 8) compress(le64(p));
    if (n) std::memcpy(buf_, p, n);  // p may be null when n is 0
    blen_ = n;
  }
  uint64_t final() {
    uint64_t b = (total_ & 0xff) << 56;
    for (size_t i = 0; i < blen_; i++) b |= uint64_t(buf_[i]) << (8 * i);
    compress(b);
    v2_ ^= 0xff;
    for (int i = 0; i < 4; i++) round();
    return v0_ ^ v1_ ^ v2_ ^ v3_;
  }

 private:
  static uint64_t rotl(uint64_t x, int b) { return (x << b) | (x >> (64 - b)); }
  static uint64_t le64(const uint8_t* p) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    uint64_t v;
    std::memcpy(&v, p, 8);  // one unaligned load on the targets (x86, ARM)
    return v;
#else
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | p[i];
    return v;
#endif
  }
  void round() {
    v0_ += v1_; v1_ = rotl(v1_, 13); v1_ ^= v0_; v0_ = rotl(v0_, 32);
    v2_ += v3_; v3_ = rotl(v3_, 16); v3_ ^= v2_;
    v0_ += v3_; v3_ = rotl(v3_, 21); v3_ ^= v0_;
    v2_ += v1_; v1_ = rotl(v1_, 17); v1_ ^= v2_; v2_ = rotl(v2_, 32);
  }
  void compress(uint64_t m) {
    v3_ ^= m;
    round();
    round();
    v0_ ^= m;
  }
  uint64_t v0_, v1_, v2_, v3_;
  uint8_t buf_[8] = {};
  size_t blen_ = 0;
  uint64_t total_ = 0;
};

inline uint64_t siphash24(const Psk& k, const uint8_t* p, size_t n) {
  SipHash24 s(k);
  s.update(p, n);
  return s.final();
}

}  // namespace now
