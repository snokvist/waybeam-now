// SPDX-License-Identifier: GPL-2.0-or-later
// Copied from waybeam-link 2dd2912 core/src/{gf256,rlc}.cpp (same author),
// without its NEON path and duplicate-symbol bookkeeping.
#include "now/rlc.h"

#include <cstring>
#include <utility>

namespace now {
namespace {

struct Gf {
  uint8_t log[256] = {};
  uint8_t exp[512] = {};  // doubled: a log sum needs no modulo
  Gf() {
    unsigned x = 1;
    for (int i = 0; i < 255; i++) {
      exp[i] = exp[i + 255] = uint8_t(x);
      log[x] = uint8_t(i);
      x <<= 1;
      if (x & 0x100) x ^= 0x11D;
    }
  }
};
const Gf& gf() {
  static const Gf t;
  return t;
}
uint8_t mul(uint8_t a, uint8_t b) { return a && b ? gf().exp[gf().log[a] + gf().log[b]] : 0; }
uint8_t inv(uint8_t a) { return gf().exp[255 - gf().log[a]]; }  // a != 0
void mul_xor(uint8_t c, const uint8_t* in, uint8_t* out, size_t n) {
  if (!c) return;
  const Gf& t = gf();
  for (size_t i = 0; i < n; i++)
    if (in[i]) out[i] ^= t.exp[t.log[c] + t.log[in[i]]];
}
std::vector<uint8_t> repair_row(unsigned k, unsigned idx) {
  std::vector<uint8_t> row(k);
  for (unsigned i = 0; i < k; i++) row[i] = inv(uint8_t((k + idx) ^ i));
  return row;
}

}  // namespace

void rlc_encode_repair(unsigned k, unsigned idx, const uint8_t* const* sources, size_t s, uint8_t* out) {
  const std::vector<uint8_t> row = repair_row(k, idx);
  std::memset(out, 0, s);
  for (unsigned i = 0; i < k; i++) mul_xor(row[i], sources[i], out, s);
}

void RlcDecoder::add(std::vector<uint8_t> row, const uint8_t* data) {
  if (can_decode()) return;
  rows_.push_back(std::move(row));
  data_.insert(data_.end(), data, data + s_);
}
void RlcDecoder::add_source(unsigned i, const uint8_t* data) {
  std::vector<uint8_t> row(k_);
  row[i] = 1;
  add(std::move(row), data);
}
void RlcDecoder::add_repair(unsigned idx, const uint8_t* data) { add(repair_row(k_, idx), data); }

// Gauss-Jordan over GF(256). Cauchy rows are MDS, so the system has full rank;
// a source row's 1 need not sit on the diagonal, hence the pivot search.
bool RlcDecoder::decode(uint8_t* out) const {
  if (!can_decode()) return false;
  const size_t k = k_, s = s_;
  std::vector<std::vector<uint8_t>> a = rows_;
  std::vector<uint8_t> b = data_;
  for (size_t col = 0; col < k; col++) {
    size_t p = col;
    while (p < k && !a[p][col]) p++;
    if (p == k) return false;  // singular: not expected from distinct symbols
    if (p != col) {
      std::swap(a[p], a[col]);
      std::swap_ranges(&b[p * s], &b[p * s] + s, &b[col * s]);
    }
    const uint8_t iv = inv(a[col][col]);
    for (auto& v : a[col]) v = mul(v, iv);
    for (size_t x = 0; x < s; x++) b[col * s + x] = mul(b[col * s + x], iv);
    for (size_t r = 0; r < k; r++) {
      const uint8_t f = a[r][col];
      if (r == col || !f) continue;
      mul_xor(f, a[col].data(), a[r].data(), k);
      mul_xor(f, &b[col * s], &b[r * s], s);
    }
  }
  std::memcpy(out, b.data(), k * s);
  return true;
}

}  // namespace now
