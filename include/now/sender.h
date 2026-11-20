// SPDX-License-Identifier: GPL-2.0-or-later
// The sender rules of docs/WIRE.md §8 and the link up/down rule of
// docs/ARCHITECTURE.md §5.5, as a pure state machine. Fed the frame counter
// as DATA is handed to the radio and every RECEIPT the Receiver accepts.
//
// The receipt is a beacon (D20): it raises and drops the link, and its
// counters give per-interval statistics for the log. Nothing here holds DATA
// back while the link is up; stale frames are the chip's to expire (§5.2).
//
// Not thread-safe: the caller serialises every call.
#pragma once
#include <algorithm>
#include <cstdint>

#include "now/wire.h"

namespace now {

// What one receipt says happened since the one before it (WIRE §8). For the
// log only.
struct Judgement {
  bool judged = false;     // false: a baseline-setting receipt, not about our epoch, or rejected
  bool rejected = false;   // about our epoch, but its counters cannot be true: ignored whole
  uint32_t delivered = 0;  // rise in `unique`
  uint32_t lost = 0;       // rise in `highest` minus rise in `unique`
  uint32_t retried = 0;    // rise in `retried`
};

class Sender {
 public:
  static constexpr uint64_t kUpWindowMs = 1000;  // §5.5: a receipt within this
  static constexpr uint8_t kHeardAgoMax = 40;    // §8: peer hears us (40 x 25 ms = 1 s)
  static constexpr uint8_t kHeardAgoUp = 1;      // §8: ...and for a down->up edge, this recently

  explicit Sender(uint32_t epoch) : epoch_(epoch) {}

  // The counter for the next DATA frame handed to the radio. 0 = it would
  // wrap: the process must exit and be restarted (WIRE §3).
  uint32_t take_counter() {
    if (counter_ == UINT32_MAX) return 0;
    return ++counter_;
  }
  uint32_t counter() const { return counter_; }
  uint32_t epoch() const { return epoch_; }

  // §7.4 told us the peer restarted: its counters for us start again.
  void on_peer_restart() { new_start(); }

  Judgement on_receipt(const Receipt& r, uint64_t now_ms) {
    Judgement j;
    // §8: counters about our epoch that cannot be true mean the receipt is
    // not our peer's own (bench 2026-11-20: two such receipts wrapped the
    // statistics by 2^32). Ignored whole: no liveness, no statistics. The
    // link is settled first: after a link-down the baseline is gone.
    update_link(now_ms);
    if (r.peer_epoch == epoch_ && !plausible(r)) {
      j.rejected = true;
      return j;
    }
    last_receipt_ms_ = now_ms;
    have_receipt_ = true;
    heard_ago_ = r.heard_ago;
    update_link(now_ms);
    if (r.peer_epoch != epoch_) return j;
    if (baseline_valid_) {
      j.judged = true;
      j.delivered = r.unique - base_.unique;
      j.retried = r.retried - base_.retried;
      // A fresh receiver's `highest` starts at the first frame it hears, so
      // loss counts from the counter at the restart or link-up, not from 0.
      const uint32_t from = std::max(base_.highest, mark_);
      const uint32_t span = r.highest > from ? r.highest - from : 0;
      j.lost = span > j.delivered ? span - j.delivered : 0;
    }
    base_ = r;
    baseline_valid_ = true;
    return j;
  }

  // §5.5: up while a receipt arrived within 1 s and it said the peer hears
  // us; from down, only on one that says it heard us within one interval.
  bool link_up(uint64_t now_ms) {
    update_link(now_ms);
    return up_;
  }

  bool peer_hears() const { return have_receipt_ && heard_ago_ <= kHeardAgoMax; }

 private:
  // The peer cannot have heard a frame not yet handed over; it counts one
  // `unique` per new `highest` and one `retried` per `unique`; and within
  // one of its epochs, all three only rise.
  bool plausible(const Receipt& r) const {
    if (r.highest > counter_ || r.unique > r.highest || r.retried > r.unique) return false;
    return !baseline_valid_ ||
           (r.highest >= base_.highest && r.unique >= base_.unique && r.retried >= base_.retried);
  }

  void update_link(uint64_t now_ms) {
    // Two threads stamp times: a `now` read before a later-stamped receipt is
    // age 0, not an unsigned wrap that reads as "down" (and a false up edge).
    const uint64_t age = now_ms > last_receipt_ms_ ? now_ms - last_receipt_ms_ : 0;
    const bool stays = peer_hears() && age <= kUpWindowMs;
    // Up again only on fresh news: a receipt that sat in the peer's chip
    // through the fade says an old heard_ago and must not raise the link.
    const bool up = up_ ? stays : stays && heard_ago_ <= kHeardAgoUp;
    if (up != up_) new_start();
    up_ = up;
  }

  // A peer restart, a link-up or a link-down: a fresh baseline, and loss
  // counted only from frames handed over after this point.
  void new_start() {
    baseline_valid_ = false;
    mark_ = counter_;
  }

  uint32_t epoch_;
  uint32_t counter_ = 0;
  uint32_t mark_ = 0;  // own counter at the last peer restart or link edge
  Receipt base_;
  bool baseline_valid_ = false;
  bool have_receipt_ = false;
  uint8_t heard_ago_ = 255;
  bool up_ = false;
  uint64_t last_receipt_ms_ = 0;
};

}  // namespace now
