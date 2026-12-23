// SPDX-License-Identifier: GPL-2.0-or-later
// The TX power an end should have now, without the radio: the chosen one, one
// on trial over it (ARCHITECTURE D51), or a camera's limit while its link is
// lost (D52, draft). want() is the one place that decides; whoever has the
// radio applies it.
//
// Trial: it ends by itself unless kept, so a camera whose new power does not
// reach the ground, or whose settings helper dies, is not lost.
// - Over at the deadline; a lower power also once the link is lost. A higher
//   one is not: a flap is why it was asked for. With a limit any is: the limit
//   carries the link then, and a trial kept on its picture would prove nothing.
// - Over is over: neither the link's return nor a late keep brings it back.
// Limit: no power over it, ever.
// - From the start until the link has been up kHoldMs without a break: the limit.
// - Link lost after that: the limit, until a power is set or kept. Going back
//   by itself could cut a link that only the limit carries.
// - The chosen power is kept as it was: without the limit it is back.
// Nothing is written here: a restart comes up on the conf's power.
// Pure; not thread-safe. Times in ms.
#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>

namespace now {

class TxPower {
 public:
  static constexpr int kMaxTrialS = 60;
  static constexpr uint64_t kHoldMs = 30000;
  enum Full { kNo, kHold, kStay };  // at the limit: not, until the link has held, until a power is set

  TxPower(int chosen, std::optional<int> max) : chosen_(chosen) { limit(max); }

  // A limit, or none. A trial over it is over.
  void limit(std::optional<int> max) {
    if (max && !max_) full_ = kHold, hold_until_ = 0;
    max_ = max;
    if (trial_ && !allows(*trial_)) trial_.reset();
  }
  std::optional<int> max() const { return max_; }
  bool allows(int qdb) const { return !max_ || qdb <= *max_; }

  // Powers allows() took. One set while the link is lost waits until it has held.
  void set(int qdb) { chosen_ = qdb, trial_.reset(), full_ = kHold, hold_until_ = 0; }
  void start_trial(int qdb, int s, uint64_t now) { trial_ = qdb, trial_until_ = now + uint64_t(s) * 1000; }
  std::optional<int> trial() const { return trial_; }
  // The ground keeps `qdb`. false: not the one on trial, or too late.
  bool keep(int qdb, uint64_t now) {
    if (trial_ != qdb || now >= trial_until_) return false;
    set(qdb);
    return true;
  }

  // Why it is at the limit, as of the last want().
  Full full() const { return max_ && !trial_ ? full_ : kNo; }
  // The power to transmit at now.
  int want(bool lost, uint64_t now) {
    if (trial_ && (now >= trial_until_ || (lost && (max_ || *trial_ < chosen_)))) trial_.reset();
    if (lost) {
      if (full_ == kNo) full_ = kStay;
      hold_until_ = now + kHoldMs;
    } else if (full_ == kHold && now >= hold_until_) {
      full_ = kNo;
    }
    if (trial_) return *trial_;
    return !max_ ? chosen_ : full_ != kNo ? *max_ : std::min(chosen_, *max_);
  }

 private:
  int chosen_;
  std::optional<int> max_, trial_;
  uint64_t trial_until_ = 0, hold_until_ = 0;
  Full full_ = kNo;
};

}  // namespace now
