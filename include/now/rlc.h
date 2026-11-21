// SPDX-License-Identifier: GPL-2.0-or-later
// Systematic Cauchy Reed-Solomon over GF(256), polynomial 0x11D, generator 2:
// the code of protocols/venc-fec.md (coordination repo). Copied from
// waybeam-link core/{include/wblink,src}/{rlc,gf256} at 2dd2912 (same author),
// scalar only: the ground decodes only after a loss.
//
// Repair symbol idx over k sources: row[i] = 1 / ((k + idx) XOR i), so
// k + idx <= 255. Any k of a block's k + r symbols recover all k sources.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace now {

// Repair symbol idx of k sources, each s bytes: out = XOR_i row[i] * sources[i].
void rlc_encode_repair(unsigned k, unsigned idx, const uint8_t* const* sources, size_t s, uint8_t* out);

// Collects any k distinct symbols of one block and solves for the sources.
class RlcDecoder {
 public:
  RlcDecoder(unsigned k, size_t s) : k_(k), s_(s) {}
  void add_source(unsigned i, const uint8_t* data);  // ignored once k are held
  void add_repair(unsigned idx, const uint8_t* data);
  bool can_decode() const { return rows_.size() >= k_; }
  // The k sources into out (source i at out + i * s); false before k symbols.
  bool decode(uint8_t* out) const;

 private:
  void add(std::vector<uint8_t> row, const uint8_t* data);
  unsigned k_;
  size_t s_;
  std::vector<std::vector<uint8_t>> rows_;  // k coefficients per held symbol
  std::vector<uint8_t> data_;               // the held symbols, s bytes each
};

}  // namespace now
