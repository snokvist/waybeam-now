// SPDX-License-Identifier: GPL-2.0-or-later
// The TX power an end should have now, without the radio. want() is the one
// place that decides; whoever has the radio applies it. Two modes:
// - Manual: the power somebody set, whatever the link does.
// - Auto (D52, draft; a camera's), like an automatic gain: from what the
//   ground says in its receipts, fast up and slow down.
//     no word from it for kSilentMs, or frames lost: the limit, at once
//     heard under kWeakDbm: up by what is missing, at once
//     heard over kStrongDbm: down kStepQdb, once a second
//   It steers by the ground's reading alone, never by what a qdB should do:
//   that differs per chip and is not exact on any.
// A limit (D52) caps both. Without one auto's is 0, the chip's default.
// On trial (D51): a power over either mode, which ends by itself unless kept:
// at its deadline, and with the link when it is lower than what it goes back
// to. Over is over: neither the link's return nor a late keep brings it back.
// Nothing is written here: a restart comes up on the conf's power.
// Pure; not thread-safe. Times in ms.
#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>

namespace now {

// What the ground's receipts said since the last want().
struct PowerHeard {
  int n = 0, sum = 0;               // readings of our frames at it, dBm
  uint32_t delivered = 0, lost = 0;  // of our frames (sender.h Judgement)
};

class TxPower {
 public:
  static constexpr int kMaxTrialS = 60;
  static constexpr int kWeakDbm = -50, kStrongDbm = -45, kStepQdb = 4;
  static constexpr int kFloorQdb = -52;  // below it an RTL8733BU gets no reliably weaker
  static constexpr uint64_t kSilentMs = 500, kDownMs = 1000, kCalmMs = 10000;  // kCalmMs: no step down this long after the limit

  TxPower(std::optional<int> set, std::optional<int> max) : set_(set), max_(max) {}

  void limit(std::optional<int> max) { max_ = max; }  // or none
  std::optional<int> max() const { return max_; }
  bool allows(int qdb) const { return !max_ || qdb <= *max_; }

  // A power allows() took; none: auto.
  void set(std::optional<int> qdb) { set_ = qdb, trial_.reset(); }
  void start_trial(int qdb, int s, uint64_t now) { trial_ = qdb, trial_until_ = now + uint64_t(s) * 1000; }
  std::optional<int> trial() const { return trial_; }
  // The ground keeps `qdb`. false: not the one on trial, or too late.
  bool keep(int qdb, uint64_t now) {
    if (trial_ != qdb || now >= trial_until_) return false;
    set(qdb);
    return true;
  }

  // The power to transmit at now. `lost`: the link is down, and no jump has it so.
  int want(bool lost, const PowerHeard& h, uint64_t now) {
    step(h, now);
    if (trial_ && (now >= trial_until_ || (lost && *trial_ < set_.value_or(0)))) trial_.reset();
    return std::min(trial_ ? *trial_ : set_.value_or(auto_), max_.value_or(0));
  }

 private:
  void step(const PowerHeard& h, uint64_t now) {
    const int top = max_.value_or(0), dbm = h.n ? h.sum / h.n : 0;
    if (h.n) silent_at_ = now + kSilentMs;
    if (set_ || trial_ || now >= silent_at_ || h.lost * 100 > h.delivered + h.lost) {
      auto_ = top, down_at_ = now + kCalmMs;
    } else if (h.n && dbm < kWeakDbm) {
      auto_ = std::min(top, auto_ + 4 * (kWeakDbm - dbm) + kStepQdb), down_at_ = now + kDownMs;
    } else if (h.n && dbm > kStrongDbm && now >= down_at_) {
      auto_ = std::min(top, std::max(kFloorQdb, auto_ - kStepQdb)), down_at_ = now + kDownMs;
    }
  }

  std::optional<int> set_, max_, trial_;  // set_ none: auto
  int auto_ = 0;  // auto's power; the limit while another one is on
  uint64_t trial_until_ = 0, silent_at_ = 0, down_at_ = 0;
};

}  // namespace now
