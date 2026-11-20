// SPDX-License-Identifier: GPL-2.0-or-later
// The rate loop of docs/ARCHITECTURE.md §5.3 and the trial batches of
// docs/WIRE.md §8, as a pure state machine. It picks the video rate between
// the floor (MCS2) and the operator's home rate; everything else is sent at
// the floor. Fed every video handover, every accepted RECEIPT with the
// Sender's Judgement of it, and a periodic tick.
//
// Whenever a call returns true the video rate changed: the caller must call
// Sender::on_rate_change() before the next DATA handover (WIRE §8 baseline).
//
// Not thread-safe: the caller serialises every call.
#pragma once
#include <array>
#include <cstdint>

#include "now/sender.h"
#include "now/wire.h"

namespace now {

class RateLoop {
 public:
  static constexpr uint8_t kFloor = 2;              // D15: MCS2
  static constexpr uint8_t kTop = 5;                // D15: MCS5
  static constexpr uint64_t kIdleMs = 1000;         // no video sent this long: floor
  static constexpr uint64_t kSilentMs = 300;        // no receipt this long: floor
  static constexpr uint64_t kLossWindowMs = 100;    // trouble: kLossMax lost within this
  static constexpr uint32_t kLossMax = 2;
  static constexpr uint32_t kRetryMinFrames = 32;   // trouble: retry share over at least this many
  static constexpr uint32_t kRetryPct = 20;         // ...of kRetryPct % or more
  static constexpr uint64_t kNoTrialsMs = 2000;     // after trouble
  static constexpr uint64_t kBatchGapMs = 100;      // one batch per this
  static constexpr uint32_t kBatchCopies = 8;
  static constexpr uint32_t kStepBatches = 3;       // step up when the last three batches
  static constexpr uint32_t kStepCopies = 22;       // delivered at least this many of 24

  // home: the operator's home rate, kFloor..kTop (clamped).
  explicit RateLoop(uint8_t home) : home_(home < kFloor ? kFloor : home > kTop ? kTop : home) {}

  uint8_t rate() const { return rate_; }          // the video rate now
  uint8_t trial_rate() const { return uint8_t(rate_ + 1); }  // WIRE §6
  uint64_t troubles() const { return troubles_; }
  uint64_t steps_up() const { return steps_up_; }

  // A video DATA frame with this counter is about to be handed over. True:
  // hand a trial copy of it over directly after it, at trial_rate(),
  // group-addressed, with the trial flag set (WIRE §4).
  bool on_video(uint32_t counter, uint64_t now_ms) {
    last_video_ms_ = now_ms;
    have_video_ = true;
    if (!batch_open_ || copies_ == kBatchCopies) return false;
    copies_++;
    last_copy_ = counter;
    return true;
  }

  // An accepted RECEIPT (receipt sequence `seq`), the Sender's Judgement of
  // it, and this end's epoch. Applies the trouble rule, closes and opens trial
  // batches, and steps up. Returns true if the rate changed.
  bool on_receipt(const Receipt& r, uint32_t seq, const Judgement& j, uint32_t own_epoch, uint64_t now_ms) {
    last_receipt_ms_ = now_ms;
    have_receipt_ = true;
    // §5.3: only an interval whose receipt followed the one before without a
    // sequence gap, and says the peer heard this end within it, is evidence
    // about the rate. Loss across a gap or a deafness is an outage.
    const bool clean = j.judged && have_seq_ && seq == last_seq_ + 1 && r.heard_ago == 0;
    last_seq_ = seq;
    have_seq_ = true;
    if (clean && trouble(j, now_ms)) {
      troubles_++;
      no_trials_until_ = now_ms + kNoTrialsMs;
      return to(kFloor);
    }
    if (r.peer_epoch != own_epoch) return false;  // trials is not about this end
    if (batch_open_ && copies_ == kBatchCopies && r.highest > last_copy_) {
      batch_open_ = false;
      if (r.trials < trials_at_open_) {  // the peer's counters restarted under the batch
        reset_history();
      } else {
        const uint32_t got = r.trials - trials_at_open_;
        batches_[batch_n_++ % kStepBatches] = got > kBatchCopies ? kBatchCopies : got;
        if (batch_n_ >= kStepBatches) {
          uint32_t sum = 0;
          for (uint32_t b : batches_) sum += b;
          if (sum >= kStepCopies) {
            steps_up_++;
            return to(uint8_t(rate_ + 1));
          }
        }
      }
    }
    if (!batch_open_ && rate_ < home_ && now_ms >= no_trials_until_ &&
        (!have_opened_ || now_ms - last_open_ms_ >= kBatchGapMs)) {
      batch_open_ = true;
      copies_ = 0;
      trials_at_open_ = r.trials;
      last_open_ms_ = now_ms;
      have_opened_ = true;
    }
    return false;
  }

  // Periodic (every few ms) with the Sender's link state. Start, a link-up
  // edge, no video for 1 s and no receipt for 300 ms all go to the floor.
  // Returns true if the rate changed.
  bool tick(bool link_up, uint64_t now_ms) {
    const bool edge = link_up && !was_up_;
    was_up_ = link_up;
    const bool idle = !have_video_ || age(now_ms, last_video_ms_) >= kIdleMs;
    const bool silent = !have_receipt_ || age(now_ms, last_receipt_ms_) >= kSilentMs;
    if (edge || idle || silent) return to(kFloor);
    return false;
  }

  // WIRE §7.4 / §8: the peer's counters for this end restarted.
  void on_peer_restart() { reset_history(); }

 private:
  static uint64_t age(uint64_t now, uint64_t then) { return now > then ? now - then : 0; }

  bool trouble(const Judgement& j, uint64_t now_ms) {
    loss_[loss_n_++ % loss_.size()] = {now_ms, j.lost};
    uint32_t lost = 0;
    for (const auto& e : loss_)
      if (e.lost && age(now_ms, e.ms) < kLossWindowMs) lost += e.lost;
    retry_delivered_ += j.delivered;
    retry_retried_ += j.retried;
    bool bad = lost >= kLossMax;
    if (retry_delivered_ >= kRetryMinFrames) {
      bad = bad || uint64_t(retry_retried_) * 100 >= uint64_t(retry_delivered_) * kRetryPct;
      retry_delivered_ = retry_retried_ = 0;
    }
    return bad;
  }

  // A rate change, a trouble event or a floor event discards the open batch
  // and the history (WIRE §8), and the loss and retry windows with them.
  bool to(uint8_t r) {
    reset_history();
    if (r == rate_) return false;
    rate_ = r;
    return true;
  }

  void reset_history() {
    batch_open_ = false;
    batch_n_ = 0;  // the three slots are all rewritten before they are read again
    loss_ = {};
    retry_delivered_ = retry_retried_ = 0;
  }

  struct Loss {
    uint64_t ms = 0;
    uint32_t lost = 0;
  };

  uint8_t home_;
  uint8_t rate_ = kFloor;  // start: floor
  bool was_up_ = false;
  bool have_video_ = false, have_receipt_ = false, have_seq_ = false;
  uint64_t last_video_ms_ = 0, last_receipt_ms_ = 0;
  uint32_t last_seq_ = 0;
  // Trouble windows. Receipts come every 25 ms, so 8 entries cover 100 ms
  // with room for jitter.
  std::array<Loss, 8> loss_{};
  uint32_t loss_n_ = 0;
  uint32_t retry_delivered_ = 0, retry_retried_ = 0;
  uint64_t no_trials_until_ = 0;
  // Trial batches.
  bool batch_open_ = false;
  uint32_t copies_ = 0, last_copy_ = 0, trials_at_open_ = 0;
  bool have_opened_ = false;
  uint64_t last_open_ms_ = 0;
  std::array<uint32_t, kStepBatches> batches_{};
  uint32_t batch_n_ = 0;
  uint64_t troubles_ = 0, steps_up_ = 0;
};

}  // namespace now
