// SPDX-License-Identifier: GPL-2.0-or-later
// D46: the auto mode's rule, without the radio. A camera in auto feeds it one
// window of its receipts' judgements (sender.h) every kWindowMs and sets the
// rung it answers (Link::set_rung). tests/auto_rule_test.cpp.
//
// - Down one rung at once when a window's loss passes 1 % or its retry share
//   passes kRetryDownPermille. A window that began before the last step is
//   not judged (its frames went at the old rate), so one bad burst moves one
//   rung.
// - Up one rung after the hold-off of clean windows (kUpCleanMs at first).
//   An up-step that fails within kUpProbeMs doubles the hold-off, up to
//   kHoldoffMaxMs; one that holds puts it back.
// - Link down: the lowest rung. Blind video goes at MCS1 in auto (D23), and
//   only the lowest rung's cap fits it; the climb starts again from there.
//
// kRetryDownPermille and the rung edges are best guesses until BENCH A4 (#87)
// measures the fade band.
#pragma once
#include <algorithm>
#include <cstdint>

#include "now/statement.h"

namespace now {

struct AutoWindow {
  bool up = false;  // the link, at the window's end
  uint32_t delivered = 0, lost = 0, retried = 0;  // summed Judgements
};

class AutoRule {
 public:
  static constexpr uint64_t kWindowMs = 250;
  static constexpr uint32_t kLossDownPermille = 10;    // 1 %
  static constexpr uint32_t kRetryDownPermille = 100;  // 10 % of delivered frames retried; A4 sets it
  static constexpr uint64_t kUpCleanMs = 5000, kUpProbeMs = 5000, kHoldoffMaxMs = 60000;

  uint8_t rung() const { return rung_; }
  uint64_t holdoff_ms() const { return holdoff_ms_; }

  // The window that ends at now_ms; the rung to run from now on.
  uint8_t on_window(const AutoWindow& w, uint64_t now_ms) {
    const uint64_t start = now_ms > kWindowMs ? now_ms - kWindowMs : 0;
    if (!w.up) {
      if (rung_) step(0, now_ms);
      clean_since_ms_ = 0;
      return rung_;
    }
    if (start < step_ms_) return rung_;  // straddles a step: not judged
    const uint64_t sent = uint64_t(w.delivered) + w.lost;
    const bool bad = uint64_t(w.lost) * 1000 > kLossDownPermille * sent ||
                     uint64_t(w.retried) * 1000 > kRetryDownPermille * w.delivered;
    if (bad) {
      clean_since_ms_ = 0;
      if (up_ms_ && now_ms - up_ms_ < kUpProbeMs) holdoff_ms_ = std::min(holdoff_ms_ * 2, kHoldoffMaxMs);
      up_ms_ = 0;
      if (rung_) step(rung_ - 1, now_ms);
      return rung_;
    }
    if (!sent) return rung_;  // nothing sent: neither clean nor bad
    if (up_ms_ && now_ms - up_ms_ >= kUpProbeMs) up_ms_ = 0, holdoff_ms_ = kUpCleanMs;  // the last up held
    if (!clean_since_ms_) clean_since_ms_ = start ? start : 1;
    if (rung_ + 1 < NOW_RUNGS && now_ms - clean_since_ms_ >= holdoff_ms_) {
      step(rung_ + 1, now_ms);
      up_ms_ = now_ms;
      clean_since_ms_ = 0;
    }
    return rung_;
  }

 private:
  void step(uint8_t to, uint64_t now_ms) {
    rung_ = to;
    step_ms_ = now_ms;
  }

  uint8_t rung_ = 0;
  uint64_t step_ms_ = 0;         // the last step
  uint64_t up_ms_ = 0;           // the last up-step, while it is on probation; 0: none
  uint64_t clean_since_ms_ = 0;  // the first clean window's start since the last bad one or step; 0: none
  uint64_t holdoff_ms_ = kUpCleanMs;
};

}  // namespace now
