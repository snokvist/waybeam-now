// SPDX-License-Identifier: GPL-2.0-or-later
// What a ground app shows, worked out here once instead of in every app: the
// last second's rates from /live's running totals, and why this ground should
// be view only. Both are reports (D2, D25): nothing in the link acts on them.
// Pure: no clock, no I/O.
#pragma once
#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>

#include "now/health.h"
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
// fec_failed and lost a second; lost_pct of the frames the camera sent (a scan
// or a jump counts, as in the verdict); fec_pct, recovered of the source
// datagrams (rv counts parity too); rssi_dbm. One without a basis in the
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
  if (const auto lost = rx_lost_between(a.rh, a.ru, b.rh, b.ru)) {
    put("lost", double(*lost) / s);
    if (b.rh > a.rh) put("lost_pct", 100 * double(*lost) / double(b.rh - a.rh));
  }
  const uint64_t rv = b.rv - a.rv, fp = b.fp - a.fp;
  if (rv > fp) put("fec_pct", 100 * double(b.fr - a.fr) / double(rv - fp));
  if (b.rn > a.rn) put("rssi_dbm", double(b.rs - a.rs) / double(b.rn - a.rn));
  return j;
}

// The last second's rates, and under "now" those since the newest sample at
// least kNowMs older: one /live interval, for a bar that must not lag.
class LiveRates {
 public:
  static constexpr uint64_t kWindowMs = 1000, kMinMs = 500, kNowMs = 40;

  void add(const LiveTotals& s) {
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

// Why a ground should not transmit to a camera, from the camera's latest
// receipt: "other_ground" (the camera hears one: heard_ago within the limit
// the link itself uses, WIRE §8), "other_key" (D34), or nullptr. `ours`: this
// ground transmits on that link id itself, so the one heard is taken to be it;
// a second ground on the same id cannot be told apart then.
inline const char* view_only_why(uint8_t heard_ago, KeyMatch km, bool ours) {
  if (!ours && heard_ago <= Sender::kHeardAgoMax) return "other_ground";
  return km == KeyMatch::Other ? "other_key" : nullptr;
}

}  // namespace now
