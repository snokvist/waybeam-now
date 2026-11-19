// SPDX-License-Identifier: GPL-2.0-or-later
// The sender arithmetic of docs/WIRE.md §8 and the link up/down rule of
// docs/ARCHITECTURE.md §5.5, as a pure state machine. Fed the frame counter
// as DATA is handed to the radio and every RECEIPT the Receiver accepts.
//
// Not built here (ARCHITECTURE §12: after cells 1–2 report): the rate loop and
// its trial batches. on_rate_change() is the one hook the loop will need.
//
// Not thread-safe: the caller serialises every call.
#pragma once
#include <algorithm>
#include <cstdint>

#include "now/wire.h"

namespace now {

struct Judgement {
  bool judged = false;     // false: a baseline-setting receipt, or not about our epoch
  uint32_t delivered = 0;  // rise in `unique`
  uint32_t lost = 0;       // highest-advance loss + tail loss, each frame counted once
  uint32_t tail_lost = 0;  // of `lost`, frames above `highest` older than one interval
  uint32_t retried = 0;    // rise in `retried`
  uint32_t in_flight = 0;  // counter - max(highest, W) at acceptance
};

class Sender {
 public:
  static constexpr uint32_t kInFlightMax = 32;     // §8: above this, DATA stops
  static constexpr uint64_t kWriteOffMs = 500;     // §8: stopped this long -> W = counter
  static constexpr uint64_t kUpWindowMs = 1000;    // §5.5: a receipt within this
  static constexpr uint8_t kHeardAgoMax = 10;      // §5.5 / §8: peer hears us

  explicit Sender(uint32_t epoch) : epoch_(epoch) {}

  // The counter for the next DATA frame handed to the radio. 0 = it would
  // wrap: the process must exit and be restarted (WIRE §3).
  uint32_t take_counter() {
    if (counter_ == UINT32_MAX) return 0;
    return ++counter_;
  }
  uint32_t counter() const { return counter_; }
  uint32_t epoch() const { return epoch_; }
  uint32_t write_off_mark() const { return w_; }

  // §7.4 told us the peer restarted: its counters for us start again.
  void on_peer_restart() {
    w_ = counter_;
    baseline_valid_ = false;
    rebase_pending_ = false;
  }

  // For the rate loop: the next baseline is the first receipt whose `highest`
  // passes the counter at which the rate changed.
  void on_rate_change() {
    rebase_pending_ = true;
    rebase_after_ = counter_;
  }

  Judgement on_receipt(const Receipt& r, uint64_t now_ms) {
    Judgement j;
    last_receipt_ms_ = now_ms;
    have_receipt_ = true;
    peer_hears_ = r.heard_ago <= kHeardAgoMax;
    update_link(now_ms);

    const bool ours = r.peer_epoch == epoch_;
    const uint32_t highest = ours ? r.highest : 0;
    j.in_flight = counter_ - std::max(highest, w_);
    if (gate_enabled_ && j.in_flight > kInFlightMax) {
      if (!gated_) {
        gated_ = true;
        gated_since_ms_ = now_ms;
      }
    } else {
      gated_ = false;
    }
    if (!ours) return j;

    if (!baseline_valid_ || (rebase_pending_ && r.highest > rebase_after_)) {
      set_baseline(r);
      rebase_pending_ = false;
      return j;
    }
    if (rebase_pending_) return j;

    j.judged = true;
    j.delivered = r.unique - base_.unique;
    j.retried = r.retried - base_.retried;
    const uint32_t from = std::max({base_.highest, w_, tail_mark_});
    if (r.highest > from) {
      const uint32_t span = r.highest - from;
      j.lost = span - std::min(j.delivered, span);
    }
    // Tail: handed over before the previous receipt arrived, still above highest.
    const uint32_t tail_from = std::max(r.highest, from);
    if (base_counter_ > tail_from) {
      j.tail_lost = base_counter_ - tail_from;
      j.lost += j.tail_lost;
      tail_mark_ = base_counter_;
    }
    set_baseline(r);
    return j;
  }

  // §5.5: up while a receipt arrived within 1 s and it said the peer hears us.
  // The down->up edge sets W and drops the baseline (§8).
  bool link_up(uint64_t now_ms) {
    update_link(now_ms);
    return up_;
  }

  // May DATA be handed over now? Link up, and not stopped by the in-flight
  // bound — or stopped for 500 ms, after which the missing frames are written
  // off (W = counter) and handover resumes.
  bool data_allowed(uint64_t now_ms) {
    if (!link_up(now_ms)) return false;
    if (gated_ && now_ms > gated_since_ms_ && now_ms - gated_since_ms_ >= kWriteOffMs) {
      w_ = counter_;
      gated_ = false;
      write_offs_++;
    }
    return !gated_;
  }

  // Cell 2 runs with the in-flight bound off and in-flight only logged.
  void set_gate_enabled(bool on) {
    gate_enabled_ = on;
    if (!on) gated_ = false;
  }
  bool gated() const { return gated_; }
  bool peer_hears() const { return peer_hears_; }
  uint64_t write_offs() const { return write_offs_; }

 private:
  void set_baseline(const Receipt& r) {
    base_ = r;
    base_counter_ = counter_;
    baseline_valid_ = true;
  }

  void update_link(uint64_t now_ms) {
    // Two threads stamp times: a `now` read before a later-stamped receipt is
    // age 0, not an unsigned wrap that reads as "down" (and a false up edge).
    const uint64_t age = now_ms > last_receipt_ms_ ? now_ms - last_receipt_ms_ : 0;
    const bool up = have_receipt_ && peer_hears_ && age <= kUpWindowMs;
    if (up && !up_) {
      w_ = counter_;
      baseline_valid_ = false;
      rebase_pending_ = false;
      gated_ = false;
    }
    up_ = up;
  }

  uint32_t epoch_;
  uint32_t counter_ = 0;
  uint32_t w_ = 0;
  uint32_t tail_mark_ = 0;
  Receipt base_;
  uint32_t base_counter_ = 0;
  bool baseline_valid_ = false;
  bool rebase_pending_ = false;
  uint32_t rebase_after_ = 0;
  bool have_receipt_ = false;
  bool peer_hears_ = false;
  bool up_ = false;
  uint64_t last_receipt_ms_ = 0;
  bool gate_enabled_ = true;
  bool gated_ = false;
  uint64_t gated_since_ms_ = 0;
  uint64_t write_offs_ = 0;
};

}  // namespace now
