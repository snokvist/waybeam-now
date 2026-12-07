// SPDX-License-Identifier: GPL-2.0-or-later
// D46: the auto mode's rule, without the radio. A camera in auto feeds it one
// window of its receipts' judgements (sender.h) about every kWindowMs (now_link
// closes it at the first 100 ms statement tick after that: about 300 ms) and
// sets the rung it answers (Link::set_rung). tests/auto_rule_test.cpp.
//
// - Down one rung at once when a window's loss passes 1 % or its retry share
//   passes kRetryDownPermille. The first window after any step is not judged:
//   receipts come after their frames, so it still counts frames sent at the
//   old rate. One bad burst moves one rung.
// - Up one rung after the hold-off of clean windows (kUpCleanMs at first). A
//   window is clean with no loss over 1 % and a retry share of at most
//   kRetryCleanPermille; one between that and kRetryDownPermille holds the
//   rung and starts the clean run again. An up-step that fails within
//   kUpProbeMs doubles the hold-off, up to kHoldoffMaxMs; one that holds puts
//   it back.
// - Link down: the lowest rung. Blind video goes at MCS1 in auto (D23), and
//   only the lowest rung's cap fits it; the climb starts again from there.
//
// The retry band (6 to 8 %) and the 2 s climb are the operator's (2026-12-07);
// BENCH A4 (#87) checks them and the rung edges against the fade band.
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
  static constexpr uint32_t kRetryDownPermille = 80;   // over 8 % of delivered frames retried: down
  static constexpr uint32_t kRetryCleanPermille = 60;  // at most 6 %: clean
  static constexpr uint64_t kUpCleanMs = 2000, kUpProbeMs = 2000, kHoldoffMaxMs = 60000;

  uint8_t rung() const { return rung_; }
  uint64_t holdoff_ms() const { return holdoff_ms_; }

  // The window that ends at now_ms (it began at the last call's); the rung to
  // run from now on.
  uint8_t on_window(const AutoWindow& w, uint64_t now_ms) {
    const uint64_t start = last_ms_ ? last_ms_ : now_ms > kWindowMs ? now_ms - kWindowMs : 0;
    last_ms_ = now_ms;
    if (!w.up) {
      if (rung_) step(0);
      clean_since_ms_ = 0;
      up_ms_ = 0;  // the up-step, if on probation, is undone already
      return rung_;
    }
    if (settle_) {  // the first window after a step: not judged
      settle_ = false;
      return rung_;
    }
    const uint64_t sent = uint64_t(w.delivered) + w.lost;
    const bool bad = uint64_t(w.lost) * 1000 > kLossDownPermille * sent ||
                     uint64_t(w.retried) * 1000 > kRetryDownPermille * w.delivered;
    if (bad) {
      clean_since_ms_ = 0;
      if (up_ms_ && now_ms - up_ms_ < kUpProbeMs) holdoff_ms_ = std::min(holdoff_ms_ * 2, kHoldoffMaxMs);
      up_ms_ = 0;
      if (rung_) step(rung_ - 1);
      return rung_;
    }
    if (!sent) return rung_;  // nothing sent: neither clean nor bad
    if (uint64_t(w.retried) * 1000 > kRetryCleanPermille * w.delivered) {  // in the band: hold, not clean
      clean_since_ms_ = 0;
      return rung_;
    }
    if (up_ms_ && now_ms - up_ms_ >= kUpProbeMs) up_ms_ = 0, holdoff_ms_ = kUpCleanMs;  // the last up held
    if (!clean_since_ms_) clean_since_ms_ = start ? start : 1;
    if (rung_ + 1 < NOW_RUNGS && now_ms - clean_since_ms_ >= holdoff_ms_) {
      step(rung_ + 1);
      up_ms_ = now_ms;
      clean_since_ms_ = 0;
    }
    return rung_;
  }

 private:
  void step(uint8_t to) {
    rung_ = to;
    settle_ = true;
  }

  uint8_t rung_ = 0;
  bool settle_ = false;          // a step since the last judged window
  uint64_t last_ms_ = 0;         // the last window's end; 0: none yet
  uint64_t up_ms_ = 0;           // the last up-step, while it is on probation; 0: none
  uint64_t clean_since_ms_ = 0;  // the first clean window's start since the last bad one or step; 0: none
  uint64_t holdoff_ms_ = kUpCleanMs;
};

}  // namespace now
