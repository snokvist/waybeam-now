// SPDX-License-Identifier: GPL-2.0-or-later
// The sender arithmetic of docs/WIRE.md §8 and the link up/down rule of
// docs/ARCHITECTURE.md §5.5, as a pure state machine. Fed the frame counter
// as DATA is handed to the radio and every RECEIPT the Receiver accepts.
//
// The rate loop and its trial batches are in now/rate.h; on_rate_change() is
// the hook it needs.
//
// Not thread-safe: the caller serialises every call.
#pragma once
#include <algorithm>
#include <array>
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
  bool wrote_off = false;  // this receipt set W (the frames above highest are gone)
};

class Sender {
 public:
  static constexpr uint32_t kInFlightMax = 32;     // §8: at most this many frames in flight
  static constexpr uint64_t kUpWindowMs = 1000;    // §5.5: a receipt within this
  static constexpr uint8_t kHeardAgoMax = 40;      // §8: peer hears us (40 x 25 ms = 1 s)
  static constexpr uint8_t kHeardAgoUp = 1;        // §8: ...and for a down->up edge, this recently
  static constexpr uint32_t kTailAge = 4;          // §8: tail loss = above highest, 4 receipts old (100 ms)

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
    heard_ago_ = r.heard_ago;
    update_link(now_ms);

    const bool ours = r.peer_epoch == epoch_;
    const uint32_t highest = ours ? r.highest : 0;
    const bool stalled = ours && have_highest_ && highest == highest_;
    highest_ = highest;
    have_highest_ = ours;
    j.in_flight = in_flight();
    // Write-off: handover is stopped, the peer heard this end within the
    // interval, and nothing more arrived. The frames above highest are gone
    // (spent their retry chains in a fade); they would be in it by now if not.
    if (gated() && stalled && r.heard_ago == 0) {
      w_ = counter_;
      write_offs_++;
      j.wrote_off = true;
    }
    if (!ours) return j;

    if (!baseline_valid_ || (rebase_pending_ && r.highest > rebase_after_)) {
      tail_n_ = 0;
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
    // Tail: handed over before the receipt kTailAge back arrived (about
    // 100 ms ago), still above highest. A younger frame may only be queued
    // behind a long retry chain; counting it would book delay as loss.
    const uint32_t tail_from = std::max(r.highest, from);
    const uint32_t tail_ref = tail_n_ >= kTailAge ? tail_ref_[tail_n_ % kTailAge] : 0;
    if (tail_ref > tail_from) {
      j.tail_lost = tail_ref - tail_from;
      j.lost += j.tail_lost;
      tail_mark_ = tail_ref;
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

  // May DATA be handed over now? Link up, and fewer than kInFlightMax frames
  // above max(highest of the last receipt, W). Checked before every handover,
  // so a fade (no receipts) stops handover after kInFlightMax frames and the
  // chip never holds more than that, whatever its own FIFO depth (D10).
  bool data_allowed(uint64_t now_ms) { return link_up(now_ms) && !gated(); }

  // Frames handed over and not yet shown delivered or written off.
  uint32_t in_flight() const { return counter_ - std::max(highest_, w_); }

  // Cell 2 runs with the in-flight bound off and in-flight only logged.
  void set_gate_enabled(bool on) { gate_enabled_ = on; }
  bool gated() const { return gate_enabled_ && in_flight() >= kInFlightMax; }
  bool peer_hears() const { return have_receipt_ && heard_ago_ <= kHeardAgoMax; }
  // The last accepted receipt: when (0: none yet) and its heard_ago.
  uint64_t last_receipt_ms() const { return have_receipt_ ? last_receipt_ms_ : 0; }
  uint8_t heard_ago() const { return heard_ago_; }
  uint64_t write_offs() const { return write_offs_; }

 private:
  void set_baseline(const Receipt& r) {
    base_ = r;
    tail_ref_[tail_n_++ % kTailAge] = counter_;
    baseline_valid_ = true;
  }

  void update_link(uint64_t now_ms) {
    // Two threads stamp times: a `now` read before a later-stamped receipt is
    // age 0, not an unsigned wrap that reads as "down" (and a false up edge).
    const uint64_t age = now_ms > last_receipt_ms_ ? now_ms - last_receipt_ms_ : 0;
    const bool stays = peer_hears() && age <= kUpWindowMs;
    // Up again only on fresh news: a receipt that sat in the peer's chip
    // through the fade says an old heard_ago and must not raise the link.
    const bool up = up_ ? stays : stays && heard_ago_ <= kHeardAgoUp;
    if (up && !up_) {
      w_ = counter_;
      baseline_valid_ = false;
      rebase_pending_ = false;
    }
    up_ = up;
  }

  uint32_t epoch_;
  uint32_t counter_ = 0;
  uint32_t w_ = 0;
  uint32_t tail_mark_ = 0;
  Receipt base_;
  std::array<uint32_t, kTailAge> tail_ref_{};  // own counter at the last kTailAge baselines
  uint32_t tail_n_ = 0;                         // baselines since the last fresh one
  bool baseline_valid_ = false;
  bool rebase_pending_ = false;
  uint32_t rebase_after_ = 0;
  bool have_receipt_ = false;
  uint8_t heard_ago_ = 255;
  uint32_t highest_ = 0;        // of the last receipt, 0 if not about our epoch
  bool have_highest_ = false;   // the last receipt was about our epoch
  bool up_ = false;
  uint64_t last_receipt_ms_ = 0;
  bool gate_enabled_ = true;
  uint64_t write_offs_ = 0;
};

}  // namespace now
