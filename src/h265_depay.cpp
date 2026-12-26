// SPDX-License-Identifier: GPL-2.0-only
#include "now/h265_depay.h"

namespace now {

namespace {

constexpr uint8_t kStartCode[4] = {0, 0, 0, 1};
constexpr uint8_t kApType = 48, kFuType = 49;

bool is_irap(uint8_t type) { return type >= 16 && type <= 23; }

// The payload of one RTP packet, after CSRCs, extension and padding.
bool parse(const uint8_t* d, size_t n, const uint8_t** pl, size_t* pn, uint8_t* pt, bool* marker,
           uint16_t* seq, uint32_t* ts) {
  if (n < 12 || (d[0] >> 6) != 2) return false;
  const bool padding = d[0] & 0x20, ext = d[0] & 0x10;
  size_t off = 12 + size_t(d[0] & 0x0f) * 4;
  if (n < off) return false;
  if (ext) {
    if (n < off + 4) return false;
    off += 4 + size_t((d[off + 2] << 8) | d[off + 3]) * 4;
    if (n < off) return false;
  }
  size_t len = n - off;
  if (padding) {
    if (len == 0 || d[n - 1] > len) return false;
    len -= d[n - 1];
  }
  if (len == 0) return false;
  *pl = d + off;
  *pn = len;
  *pt = d[1] & 0x7f;
  *marker = d[1] & 0x80;
  *seq = uint16_t((d[2] << 8) | d[3]);
  *ts = (uint32_t(d[4]) << 24) | (uint32_t(d[5]) << 16) | (uint32_t(d[6]) << 8) | d[7];
  return true;
}

}  // namespace

void H265Depay::note(const uint8_t* nal, size_t n) {
  const uint8_t type = nal_type(nal);
  au_.irap |= is_irap(type);
  if (type == 33) au_.sps.assign(nal, nal + n);
}

void H265Depay::append(const uint8_t* nal, size_t n) {
  if (n == 0) return;
  note(nal, n);
  au_.data.insert(au_.data.end(), kStartCode, kStartCode + 4);
  au_.data.insert(au_.data.end(), nal, nal + n);
}

bool H265Depay::depayload(const uint8_t* p, size_t n) {
  if (n < 2) return false;
  const uint8_t type = nal_type(p);
  if (type == kApType) {
    if (in_fu_) au_.damaged = true;  // the NAL in fragments never ended
    in_fu_ = false;
    size_t off = 2;
    if (n <= off) return false;
    while (off + 2 <= n) {
      const size_t sz = size_t((p[off] << 8) | p[off + 1]);
      off += 2;
      if (off + sz > n) return false;
      append(p + off, sz);
      off += sz;
    }
    return off == n;  // a byte left over: cut short
  }
  if (type == kFuType) {
    if (n < 3) return false;
    const uint8_t h = p[2], nal_type = h & 0x3f;
    if (h & 0x80) {  // start
      if (in_fu_) au_.damaged = true;  // the one before never ended
      fu_.assign(kStartCode, kStartCode + 4);
      fu_.push_back(uint8_t((p[0] & 0x81) | (nal_type << 1)));
      fu_.push_back(p[1]);
      in_fu_ = true;
    } else if (!in_fu_) {
      return false;  // its start was lost
    }
    fu_.insert(fu_.end(), p + 3, p + n);
    if (h & 0x40) {  // end
      note(fu_.data() + 4, fu_.size() - 4);
      au_.data.insert(au_.data.end(), fu_.begin(), fu_.end());
      in_fu_ = false;
    }
    return true;
  }
  if (in_fu_) au_.damaged = true;
  in_fu_ = false;
  append(p, n);
  return true;
}

void H265Depay::finish(bool damaged) {
  if (!have_au_) return;
  have_au_ = false;
  if (in_fu_) {  // a NAL that never ended
    damaged = true;
    in_fu_ = false;
  }
  au_.damaged |= damaged;
  if (au_.data.empty()) {  // nothing usable: not emitted, so the next AU says that one is missing
    au_ = AccessUnit{};
    lost_ = true;
    return;
  }
  st_.aus++;
  st_.damaged_aus += au_.damaged;
  st_.irap_aus += au_.irap;
  st_.sps_aus += !au_.sps.empty();
  last_au_bytes_ = au_.data.size();
  sink_(std::move(au_));
  au_ = AccessUnit{};
}

void H265Depay::push(const uint8_t* d, size_t n) {
  const uint8_t* pl;
  size_t pn;
  uint8_t pt;
  bool marker;
  uint16_t seq;
  uint32_t ts;
  if (!parse(d, n, &pl, &pn, &pt, &marker, &seq, &ts)) {
    st_.bad++;
    lost_ = true;
    return;
  }
  if (pt == kParityPt) {
    st_.parity++;
    return;
  }
  if (pt == kAudioPt) {
    const uint16_t step = uint16_t(seq - last_aseq_);
    if (have_aseq_ && step == 0) {
      st_.audio_dup++;
      return;
    }
    if (have_aseq_ && step >= 0x8000 && uint16_t(last_aseq_ - seq) < kReorderPackets) {
      if (st_.audio_lost) st_.audio_lost--;  // a late one, counted lost when it was skipped
    } else {
      if (have_aseq_ && step < 0x8000) st_.audio_lost += step - 1;  // else a restarted sender: resync
      have_aseq_ = true;
      last_aseq_ = seq;
    }
    st_.audio++;
    if (audio_) audio_(pl, pn, seq, ts);
    return;
  }
  // The first video payload type is the stream; another one on the socket is not
  // ours. Unless it is all that arrives: then the lock was wrong, or the sender
  // changed type, and it moves over.
  if (pt_ < 0) pt_ = pt;
  if (pt != pt_) {
    st_.foreign++;
    if (++foreign_run_ < kRelatchPackets) return;
    pt_ = pt;
    have_seq_ = false;
    lost_ = true;
  }
  foreign_run_ = 0;
  const uint32_t ssrc = uint32_t(d[8]) << 24 | uint32_t(d[9]) << 16 | uint32_t(d[10]) << 8 | d[11];
  if (have_seq_ && ssrc != ssrc_) {
    st_.gaps++;  // a restarted sender: its numbers say nothing about the last ones
    lost_ = true;
    in_fu_ = false;
    have_seq_ = false;
  }
  if (have_seq_) {
    const uint16_t step = uint16_t(seq - last_seq_);
    if (step == 0) {
      st_.dup++;
      return;
    }
    if (uint16_t(last_seq_ - seq) < kReorderPackets) {
      st_.late++;
      return;
    }
    if (step != 1) {
      st_.gaps++;
      lost_ = true;
      in_fu_ = false;
    }
  }
  have_seq_ = true;
  last_seq_ = seq;
  ssrc_ = ssrc;
  st_.packets++;

  if (have_au_ && ts != au_.rtp_ts) finish(true);  // its marker was lost
  if (!have_au_) {
    have_au_ = true;
    au_.rtp_ts = ts;
    au_.data.reserve(last_au_bytes_ + last_au_bytes_ / 2);  // headroom: a bigger AU than the last needs no realloc
  }
  au_.damaged |= lost_;  // a loss before this packet, in this AU or at its start
  lost_ = false;
  if (!depayload(pl, pn)) {
    st_.bad++;
    au_.damaged = true;
  }
  if (au_.data.size() + (in_fu_ ? fu_.size() : 0) > kMaxAuBytes) {
    st_.oversize++;
    au_ = AccessUnit{};
    have_au_ = in_fu_ = false;
    lost_ = true;
    return;
  }
  if (marker) finish(false);
}

}  // namespace now
