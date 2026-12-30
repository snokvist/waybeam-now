// SPDX-License-Identifier: GPL-2.0-only
// The ground's venc FEC filter: contract in include/now/fec.h, wire in
// protocols/venc-fec.md (coordination repo).
#include "now/fec.h"

#include <algorithm>
#include <cstring>

#include "now/rlc.h"

namespace now {
namespace {

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// venc-fec.md "Detection": PT 100, a type-63 NAL header, version 0, k >= 1, k + idx <= 255.
bool is_parity(const uint8_t* d, size_t n) {
  return n >= 20 && (d[1] & 0x7F) == kFecPt && d[12] == 0x7E && (d[13] & 0xC7) == 0x01 && d[14] >= 1 &&
         d[14] + d[15] <= 255;
}

}  // namespace

uint32_t FecFilter::ext(uint16_t seq) const { return next_ + uint32_t(int16_t(uint16_t(seq - uint16_t(next_)))); }

void FecFilter::push(const uint8_t* d, size_t n, uint64_t now_us, uint32_t counter) {
  if (n < 12 || (d[0] & 0xC0) != 0x80) return emit_(d, n);
  const uint32_t ssrc = be32(d + 8);
  if (is_parity(d, n)) {
    parity_pkts++;
    if (!have_ssrc_ || (ssrc ^ kFecSsrcXor) != ssrc_) {
      end_frame();
      since_parity_ = kFecArmFrames;
      have_ssrc_ = true;
      ssrc_ = ssrc ^ kFecSsrcXor;
      next_ = 1u << 20 | get_be16(d + 16);  // extended seqs start at this block
      ts_ = be32(d + 4);
      last_us_ = now_us;
    }
    resync(get_be16(d + 16), be32(d + 4), now_us);
    if (earlier(be32(d + 4)) && late(get_be16(d + 16), be32(d + 4))) return;  // an earlier frame's parity, late: its frame is released
    return parity(d, n, now_us, counter);
  }
  if (!have_ssrc_ || ssrc != ssrc_) return pass(d, n, now_us);
  resync(get_be16(d + 2), be32(d + 4), now_us);
  pt_ = d[1] & 0x7F;
  // Late, from a second receiving adapter (an ear): an earlier frame's
  // datagram never ends this frame, and armed, a source already released
  // (rebuilt or given up on) is never forwarded twice or out of order.
  const uint16_t seq = get_be16(d + 2);
  if (earlier(be32(d + 4)) && late(seq, be32(d + 4))) return armed() ? void(late_dropped++) : pass(d, n, now_us);
  new_frame(be32(d + 4));
  uint32_t e = ext(seq);
  if (!armed()) {
    next_ = std::max(next_, e + 1);
    late_run_ = 0;
    return pass(d, n, now_us);
  }
  if (e < next_) {
    if (late(seq, be32(d + 4))) return void(late_dropped++);
    e = ext(seq);
  }
  late_run_ = 0;
  if (!pkts_.try_emplace(e, d, d + n).second) return;  // a duplicate of one held
  held_bytes_ += n;
  if (blk_.k && !blk_.done && e - blk_.base < blk_.k) try_decode();  // late, after its parity (an ear)
  drain(now_us);
}

// RTP that no parity covers: at once, or with an ear in order (fec.h).
void FecFilter::pass(const uint8_t* d, size_t n, uint64_t now_us) {
  if (!hold_l) {
    ear_release(UINT32_MAX);  // what waited when the ear went
    ear_next_ = 0;            // another ear starts anew
    return emit_(d, n);
  }
  if ((d[1] & 0x7F) == kAudioPt) return emit_(d, n);
  const uint32_t ssrc = be32(d + 8);
  const uint16_t seq = get_be16(d + 2);
  int step = int16_t(uint16_t(seq - uint16_t(ear_next_)));
  if (!ear_next_ || ssrc != ear_ssrc_ || step >= kEarWindow || step < -kEarWindow) {
    ear_release(UINT32_MAX);
    ear_ssrc_ = ssrc;
    ear_next_ = 1u << 20 | seq;
    step = 0;
  }
  if (step < 0) {
    late_passed++;
    return emit_(d, n);
  }
  const uint32_t e = ear_next_ + uint32_t(step);
  reordered += !ear_wait_.empty() && e < ear_wait_.rbegin()->first;
  if (step == 0) {
    ear_next_++;
    emit_(d, n);
    return ear_release(0);
  }
  ear_wait_.emplace(e, Waiting{now_us, std::vector<uint8_t>(d, d + n)});
  if (ear_wait_.size() > kEarHoldPackets) ear_release(ear_wait_.begin()->first);
}

// Forward what waits up to `upto`, past its gaps, and what follows in order.
void FecFilter::ear_release(uint32_t upto) {
  while (!ear_wait_.empty()) {
    const auto it = ear_wait_.begin();
    if (it->first > upto && it->first > ear_next_) return;
    ear_next_ = it->first + 1;
    const std::vector<uint8_t> p = std::move(it->second.p);
    ear_wait_.erase(it);
    emit_(p.data(), p.size());
  }
}

// After a long silence the seq may have moved by any amount: start the
// extended seqs again at this datagram.
void FecFilter::resync(uint16_t seq, uint32_t ts, uint64_t now_us) {
  // Two adapters stamp on their own threads: an ear's datagram can be a little
  // older than the last one taken. That is no silence, and it never rewinds.
  if (now_us <= last_us_) return;
  if (now_us - last_us_ > kFecResyncUs) restart(seq, ts);
  last_us_ = now_us;
}

void FecFilter::restart(uint16_t seq, uint32_t ts) {
  end_frame();
  next_ = 1u << 20 | seq;
  ts_ = ts;  // the timestamp may have moved by any amount too
  late_run_ = 0;
}

// A datagram behind the current frame or seq. False: it ends a run of
// kFecLateRun, so what they are behind was not the stream's; the filter has
// started over at this one.
bool FecFilter::late(uint16_t seq, uint32_t ts) {
  if (++late_run_ < kFecLateRun) return true;
  restart(seq, ts);
  return false;
}

void FecFilter::new_frame(uint32_t ts) {
  if (ts == ts_) return;
  end_frame();
  ts_ = ts;
}

void FecFilter::parity(const uint8_t* d, size_t n, uint64_t now_us, uint32_t counter) {
  new_frame(be32(d + 4));
  frame_parity_ = true;
  const uint32_t base = ext(get_be16(d + 16));
  if (!armed()) {  // passed through; the next frame starts right after this block
    next_ = std::max(next_, base + d[14]);
    return;
  }
  if (blk_.k && base < blk_.base) return;  // an earlier block's, late (an ear): that block is final
  if (!blk_.k || blk_.base != base) {
    give_up(base);  // parity comes in block order: every earlier block is final
    blk_ = Block{false, (d[13] & 0x20) != 0, base, d[14], {}};
  }
  if (!blk_.done) {
    blk_.parity.push_back({d[15], std::vector<uint8_t>(d + 18, d + n)});
    try_decode();
  }
  drain(now_us);  // also for parity not needed: the stream is still coming
  // L: no more parity for this frame, so its gaps are final now. Also when
  // this block was decoded already: a later one may have had no parity.
  if (d[13] & kFecLast) {
    l_wait_ = true;
    l_counter_ = counter;
    if (!hold_l) reach(counter);
  }
}

void FecFilter::reach(uint32_t acker_top) {
  if (!l_wait_ || acker_top < l_counter_) return;
  give_up(end_all());
  blk_.done = true;
  l_wait_ = false;
}

void FecFilter::try_decode() {
  const size_t s = blk_.parity.back().sym.size();
  std::vector<unsigned> missing;
  for (unsigned i = 0; i < blk_.k; i++)
    if (!pkts_.count(blk_.base + i)) missing.push_back(i);
  if (blk_.parity.size() < missing.size()) return;
  blk_.done = true;  // complete, or decoded below: later parity of this block is ignored
  if (missing.empty()) return;
  RlcDecoder dec(blk_.k, s);
  std::vector<uint8_t> sym(s);
  for (unsigned i = 0; i < blk_.k; i++) {
    const auto it = pkts_.find(blk_.base + i);
    if (it == pkts_.end()) continue;
    const size_t len = it->second.size() - 12;
    if (len + 2 > s) return;  // not this block's source
    std::fill(sym.begin(), sym.end(), 0);
    sym[0] = uint8_t(len >> 8);
    sym[1] = uint8_t(len);
    std::memcpy(&sym[2], it->second.data() + 12, len);
    dec.add_source(i, sym.data());
  }
  for (const auto& p : blk_.parity) {
    if (p.sym.size() != s) return;
    dec.add_repair(p.idx, p.sym.data());
  }
  std::vector<uint8_t> out(blk_.k * s);
  if (!dec.decode(out.data())) return;
  for (unsigned i : missing) {
    const uint8_t* src = &out[i * s];
    const size_t len = get_be16(src);
    const uint32_t e = blk_.base + i;
    if (len + 2 > s || e < next_) continue;
    const uint16_t seq = uint16_t(e);
    const uint8_t h[12] = {0x80, uint8_t(pt_ | (blk_.end && i == blk_.k - 1 ? 0x80 : 0)), uint8_t(seq >> 8),
                           uint8_t(seq), uint8_t(ts_ >> 24), uint8_t(ts_ >> 16), uint8_t(ts_ >> 8), uint8_t(ts_),
                           uint8_t(ssrc_ >> 24), uint8_t(ssrc_ >> 16), uint8_t(ssrc_ >> 8), uint8_t(ssrc_)};
    std::vector<uint8_t>& p = pkts_[e];
    p.assign(h, h + 12);
    p.insert(p.end(), src + 2, src + 2 + len);
    held_bytes_ += p.size();
    recovered++;
  }
}

void FecFilter::drain(uint64_t now_us) {
  for (auto it = pkts_.find(next_); it != pkts_.end() && it->first == next_; ++it, ++next_) release(it->second);
  if (held_bytes_ > kFecHoldBytes) give_up(end_all());
  hold_since_ = held_bytes_ ? now_us : 0;  // something came: the stall backstop starts again
}

void FecFilter::release(const std::vector<uint8_t>& p) {
  held_bytes_ -= p.size();
  emit_(p.data(), p.size());
}

// Forward everything held before `end`, in order, past the gaps.
void FecFilter::give_up(uint32_t end) {
  bool gap = false;
  for (auto it = pkts_.lower_bound(next_); it != pkts_.end() && it->first < end; ++it) {
    gap |= it->first != next_;
    release(it->second);
    next_ = it->first + 1;
  }
  if (next_ < end) gap = true, next_ = end;
  failed_blocks += gap;
  if (!held_bytes_) hold_since_ = 0;
}

uint32_t FecFilter::end_all() const {
  uint32_t end = next_;
  if (!pkts_.empty()) end = std::max(end, pkts_.rbegin()->first + 1);
  return std::max(end, blk_.base + blk_.k);
}

void FecFilter::end_frame() {
  give_up(end_all());
  since_parity_ = frame_parity_ ? 0 : std::min(since_parity_ + 1, kFecArmFrames);
  frame_parity_ = false;
  pkts_.clear();
  blk_ = Block{};
  l_wait_ = false;
  if (armed() && ssrc_ == ear_ssrc_) {  // from here on the parity's rules order this stream
    ear_release(UINT32_MAX);
    ear_next_ = 0;
  }
}

void FecFilter::tick(uint64_t now_us, uint64_t heard_us) {
  if (hold_since_ && now_us - hold_since_ >= kFecStallUs) give_up(end_all());
  uint32_t upto = 0;  // the last one that has waited its time; those before it need not wait on
  for (const auto& [e, w] : ear_wait_)
    if (w.since + kEarHoldUs <= heard_us) upto = e;
  if (upto) ear_release(upto);
}

uint64_t FecFilter::due_us(uint64_t now_us) const {
  uint64_t at = hold_since_ ? hold_since_ + kFecStallUs : UINT64_MAX;
  for (const auto& [e, w] : ear_wait_) at = std::min(at, w.since + kEarHoldUs);
  if (at == UINT64_MAX) return at;
  return at > now_us ? at - now_us : 0;
}

}  // namespace now
