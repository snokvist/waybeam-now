// SPDX-License-Identifier: GPL-2.0-only
// What a ground app shows, worked out here once instead of in every app: the
// last second's rates from /live's running totals, and why this ground should
// be view only. Both are reports (D2, D25): nothing in the link acts on them.
// Pure: no clock, no I/O.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>

#include "now/health.h"
#include "now/receiver.h"
#include "now/sender.h"
#include "now/wire.h"

namespace now {

// The running totals behind /live's rates at one instant, under its keys.
struct LiveTotals {
  uint64_t t_ms = 0;
  uint64_t rv = 0, fp = 0;  // video datagrams received, and the parity among them
  uint64_t fr = 0, ff = 0;  // the FEC filter's recovered packets and failed blocks
  uint64_t rh = 0, ru = 0;  // the receiver's highest and unique
  int64_t rs = 0;           // RSSI sum and count
  uint64_t rn = 0;
};

// The rates between two samples, as JSON members: received, fec_recovered,
// fec_failed and lost a second; lost_pct of the frames the camera sent; fec_pct,
// recovered of the source datagrams, recovered ones included (rv counts parity
// too); rssi_dbm. Loss shows when the next frame is heard, never during the
// silence: an outage, a scan or a jump is booked at its end. One without a basis in the
// interval is left out, never 0.
inline std::string rates_json(const LiveTotals& a, const LiveTotals& b) {
  if (b.t_ms <= a.t_ms) return "";
  const double s = double(b.t_ms - a.t_ms) / 1000;
  std::string j;
  auto put = [&j](const char* k, double v) {
    char c[64];
    std::snprintf(c, sizeof c, "%s\"%s\":%.2f", j.empty() ? "" : ",", k, v);
    j += c;
  };
  put("received", double(b.rv - a.rv) / s);
  put("fec_recovered", double(b.fr - a.fr) / s);
  put("fec_failed", double(b.ff - a.ff) / s);
  if (const auto lost = rx_lost_between(a.rh, a.ru, b.rh, b.ru); lost && b.rh > a.rh) {
    put("lost", double(*lost) / s);
    put("lost_pct", 100 * double(*lost) / double(b.rh - a.rh));
  }
  const uint64_t rv = b.rv - a.rv, fp = b.fp - a.fp, fr = b.fr - a.fr;
  if (rv > fp) put("fec_pct", 100 * double(fr) / double(rv - fp + fr));
  if (b.rn > a.rn) put("rssi_dbm", double(b.rs - a.rs) / double(b.rn - a.rn));
  return j;
}

// The last second's rates, and under "now" those since the newest sample at
// least kNowMs older: one /live interval, for a bar that must not lag.
class LiveRates {
 public:
  static constexpr uint64_t kWindowMs = 1000, kMinMs = 500, kNowMs = 40;
  static constexpr uint64_t kGapMs = 1500;  // samples further apart: a stall, start over

  void add(const LiveTotals& s) {
    if (!w_.empty() && s.t_ms - w_.back().t_ms > kGapMs) w_.clear();
    w_.push_back(s);
    while (w_.size() > 2 && s.t_ms - w_[1].t_ms >= kWindowMs) w_.pop_front();
  }
  // One JSON object, or "" under kMinMs of samples.
  std::string json() const {
    if (w_.size() < 2 || w_.back().t_ms - w_.front().t_ms < kMinMs) return "";
    std::string j = "{" + rates_json(w_.front(), w_.back());
    for (auto p = w_.rbegin() + 1; p != w_.rend(); ++p)
      if (w_.back().t_ms - p->t_ms >= kNowMs) {
        j += ",\"now\":{" + rates_json(*p, w_.back()) + "}";
        break;
      }
    return j + "}";
  }

 private:
  std::deque<LiveTotals> w_;
};

// A ground's `highest` and `unique` for its reports. The camera's control for
// another ground (view only, or two that transmit) shares the video's counter, but it is tagged for that ground
// (D29), so the receiver drops it uncounted (WIRE §7.6) and the next video
// frame would show a gap that is no loss. Here each such counter is one frame
// heard. For the report only: untagged, so anyone can forge one; a counter far
// ahead of the receiver's own is left out, or forged ones would hide all loss after them.
class HeardCount {
 public:
  static constexpr uint32_t kAheadMax = 2000;  // about 2 s of frames
  static constexpr uint32_t kStep = 64;        // from the last one: control alone, for long, takes it past kAheadMax
  void on_frame(const Verdict& v, const uint8_t* mpdu, size_t len, const Receiver& r) {
    if (v.peer_restarted) top_ = 0, extra_ = 0;
    if (v.resynced) top_ = 0;  // it may stand on the forged counter the receiver just left
    if (v.drop != Drop::BadTag && v.drop != Drop::NoKey) return;
    const auto f = view_mpdu(mpdu, len);
    if (!f || (f->hdr.flags & kFlagRc) || f->hdr.counter <= highest(r) ||
        (f->hdr.counter - r.highest() > kAheadMax && f->hdr.counter - highest(r) > kStep)) return;  // RC counts apart; a resend; forged
    top_ = f->hdr.counter;
    extra_++;
  }
  uint32_t highest(const Receiver& r) const { return std::max(r.highest(), top_); }
  uint64_t unique(const Receiver& r) const { return r.unique() + extra_; }

 private:
  uint32_t top_ = 0;
  uint64_t extra_ = 0;
};

// Why a ground should not transmit to a camera, from the camera's receipts:
// "other_ground" (it hears one, heard_ago within the limit the link itself
// uses, WIRE §8, and the epoch it holds is not `own_epoch`, this run's),
// "other_key" (D34), or "none". An app must read a missing answer as not
// known, never as "none"; and "none" is only what the camera hears now, so a
// linked ground in a fade gives it too.
inline bool holds_other_ground(uint8_t heard_ago, uint32_t peer_epoch, uint32_t own_epoch) {
  return heard_ago <= Sender::kHeardAgoMax && peer_epoch != own_epoch;
}
inline const char* view_only_why(bool other_ground, KeyMatch km) {
  return other_ground ? "other_ground" : km == KeyMatch::Other ? "other_key" : "none";
}

// other_ground, held. A camera that hears two grounds holds the one it heard
// last, and its receipts can stay in step with one of them: 1.9 s at most in
// 76 s with two RTL8812BUs (BENCH 2026-12-23).
class OtherGround {
 public:
  static constexpr uint64_t kHoldUs = 5000000;
  void on_receipt(uint64_t t_us, uint8_t heard_ago, uint32_t peer_epoch, uint32_t own_epoch) {
    if (holds_other_ground(heard_ago, peer_epoch, own_epoch)) until_ = t_us + kHoldUs;
  }
  bool now(uint64_t t_us) const { return t_us < until_; }

 private:
  uint64_t until_ = 0;
};

}  // namespace now
