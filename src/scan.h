// SPDX-License-Identifier: GPL-2.0-only
// The ground's scan (ARCHITECTURE D31), without the radio: which channel to
// tune to and when, which frames are heard, and the list it ends with. The
// caller (now_link's main thread) does the tuning and hands every received
// frame here first. Pure; not thread-safe.
//
// - It goes through kChannels at 20 MHz and then, on an adapter that has it,
//   through all of them again at 10: a camera is heard only at its own width.
// - A dwell listens kDwellUs on one of kChannels. Frames stamped within
//   kSettleUs after any tune (the way home included) may be from the channel
//   before and are dropped.
// - A channel the chip refuses is listed and skipped at once: the radio is
//   still on the channel before.
// - rows(): one per camera, on the channel it was heard strongest on (by
//   mean RSSI; the lowest channel on a tie). The others are `also`: a camera
//   near the ground is also heard 25-30 dB weaker at +60 MHz (bench
//   2026-11-22, two ground chips). heard() keeps every channel's own figures.
// - occ(): each dwelt channel's occupancy, which the caller measures (frames
//   from no link and their strongest RSSI, the busy airtime) and hands in at
//   the dwell's end, before next(). From the 20 MHz pass only.
#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

#include "now/wire.h"
#include "state.h"

namespace now {

class Scan {
 public:
  static constexpr uint64_t kDwellUs = 150000;
  static constexpr uint64_t kSettleUs = 10000;

  struct Heard {
    uint8_t ch = 0;
    bool narrow = false;  // heard at 10 MHz
    ScanHit h;  // the latest receipt's
    int64_t rssi_sum = 0;
    uint32_t n = 0;
    int rssi() const { return int(rssi_sum / int64_t(n)); }
  };
  struct Row {
    Heard best;
    std::vector<uint8_t> also;
  };
  struct Tune {
    uint8_t ch;
    bool narrow;
    bool full;  // the way home: the whole channel set
  };
  struct Occ {
    uint8_t ch = 0;
    uint32_t frames = 0;
    int rssi_max = 0;            // meaningful when frames > 0
    std::optional<uint8_t> busy;  // nullopt: no reading, never a quiet 0
    uint32_t busy_us = 0;        // the window measured
  };


  bool running() const { return running_; }
  // While running: the channel being listened to, and its index.
  uint8_t channel() const { return kChannels[i_ % kNumChannels]; }
  bool narrow() const { return i_ >= kNumChannels; }  // the second pass
  size_t index() const { return i_; }
  size_t dwells() const { return n_; }  // in both passes

  // Starts a scan at `now`, to end on `home` (at 10 MHz with home_narrow):
  // the first tune. `both`: with the 10 MHz pass.
  Tune start(uint64_t now, uint8_t home, bool home_narrow = false, bool both = false) {
    home_ = home;
    home_narrow_ = home_narrow;
    n_ = both ? 2 * kNumChannels : kNumChannels;
    heard_.clear();
    refused_.clear();
    occ_.clear();
    seq_++;
    i_ = 0;
    retune_max_us_ = 0;
    t0_ = now;
    running_ = true;
    return {kChannels[0], false, false};
  }
  // The last tune returned at `now`, after `took_us`; ok false: refused.
  void tuned(bool ok, uint64_t now, uint64_t took_us) {
    settle_until_ = now + kSettleUs;
    if (!running_) return;
    retune_max_us_ = std::max(retune_max_us_, took_us);
    if (!ok && std::find(refused_.begin(), refused_.end(), channel()) == refused_.end()) refused_.push_back(channel());
    dwelt_ = ok;
    dwell_end_ = ok ? now + kDwellUs : now;
  }
  // The dwell is over: next() is due, and a tuned channel's occupancy is
  // wanted first.
  bool dwell_over(uint64_t now) const { return running_ && dwelt_ && now >= dwell_end_; }
  void occupancy(uint32_t frames, int rssi_max, std::optional<uint8_t> busy, uint32_t busy_us) {
    if (!running_ || !dwelt_) return;
    if (!narrow()) occ_.push_back({channel(), frames, rssi_max, busy, busy_us});
    dwelt_ = false;  // once per dwell
  }
  // The next tune once the dwell is over; after the last channel, home, and
  // the scan has ended.
  std::optional<Tune> next(uint64_t now) {
    if (!running_ || now < dwell_end_) return std::nullopt;
    if (i_ + 1 < n_) return i_++, Tune{channel(), narrow(), false};
    running_ = false;
    return Tune{home_, home_narrow_, true};
  }
  // How long the caller may wait for a frame before next() is due.
  uint64_t wait_us(uint64_t now, uint64_t cap) const {
    return !running_ ? cap : std::min(cap, dwell_end_ > now ? dwell_end_ - now : 0);
  }
  // A received frame: true when it is the scan's, not the Link's (all of
  // them while running, and the stale ones after a tune). A camera receipt
  // heard on the dwell's channel is listed.
  bool take(uint64_t t_us, const uint8_t* mpdu, size_t len, int rssi) {
    if (t_us < settle_until_) return true;
    if (!running_) return false;
    if (const auto h = scan_hit(mpdu, len)) {
      auto e = std::find_if(heard_.begin(), heard_.end(),
                            [&](const Heard& x) { return x.ch == channel() && x.narrow == narrow() && x.h.link_id == h->link_id; });
      if (e == heard_.end()) e = heard_.insert(heard_.end(), Heard{channel(), narrow(), *h, 0, 0});
      e->h = *h;
      e->rssi_sum += rssi;
      e->n++;
    }
    return true;
  }

  std::vector<Row> rows() const {
    std::vector<Heard> s = heard_;
    std::sort(s.begin(), s.end(), [](const Heard& a, const Heard& b) {
      if (a.h.link_id != b.h.link_id) return a.h.link_id < b.h.link_id;
      return a.rssi() != b.rssi() ? a.rssi() > b.rssi() : a.ch < b.ch;
    });
    std::vector<Row> r;
    for (const Heard& e : s) {
      if (!r.empty() && r.back().best.h.link_id == e.h.link_id) r.back().also.push_back(e.ch);
      else r.push_back(Row{e, {}});
    }
    for (Row& x : r) std::sort(x.also.begin(), x.also.end());
    std::sort(r.begin(), r.end(), [](const Row& a, const Row& b) { return a.best.ch < b.best.ch; });
    return r;
  }
  const std::vector<Heard>& heard() const { return heard_; }
  const std::vector<uint8_t>& refused() const { return refused_; }
  const std::vector<Occ>& occ() const { return occ_; }
  uint64_t retune_max_us() const { return retune_max_us_; }
  uint64_t started_us() const { return t0_; }
  uint32_t seq() const { return seq_; }  // scans started since this process began

 private:
  uint8_t home_ = 0;
  bool home_narrow_ = false;
  bool running_ = false, dwelt_ = false;
  size_t i_ = 0, n_ = kNumChannels;
  uint32_t seq_ = 0;
  uint64_t dwell_end_ = 0, settle_until_ = 0, t0_ = 0, retune_max_us_ = 0;
  std::vector<Heard> heard_;
  std::vector<uint8_t> refused_;
  std::vector<Occ> occ_;
};

}  // namespace now
