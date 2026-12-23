// SPDX-License-Identifier: GPL-2.0-or-later
// The TX power an end should have now, without the radio. want() is the one
// place that decides; whoever has the radio applies it. Two modes:
// - Manual: the power somebody set, whatever the link does.
// - Auto (D52, draft; a camera's), like an automatic gain: from what the
//   ground says in its receipts, fast up and slow down.
//     no word from it for kSilentMs, or frames lost or often retried: the limit, at once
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
  int dbm = 0;  // our frames there: the weakest, so a second ground's cannot hide it; 0: none
  uint32_t delivered = 0, lost = 0, retried = 0;  // of our frames (sender.h Judgement)
  int last[2] = {0, 0};  // the two readings before; 0: none yet
  // Each reading counts as the middle one of it and the two before: one weak one alone does nothing.
  void add(int d) {
    if (!d) return;
    dbm = std::min(dbm, last[1] ? std::max(std::min(d, last[0]), std::min(std::max(d, last[0]), last[1])) : d);
    last[1] = last[0], last[0] = d;
  }
  PowerHeard take() {  // what there is; the next one starts empty, but for the readings before
    PowerHeard h = *this;
    dbm = 0, delivered = lost = retried = 0;
    return h;
  }
};

class TxPower {
 public:
  static constexpr int kMaxTrialS = 60;
  static constexpr int kWeakDbm = -60, kStrongDbm = -55, kStepQdb = 4;
  static constexpr int kFloorQdb = -52;  // below it an RTL8733BU gets no reliably weaker
  static constexpr uint32_t kFewLost = 3;  // so one lost frame now and then is no reason
  static constexpr uint64_t kSilentMs = 500, kDownMs = 1000, kCalmMs = 10000, kCountMs = 1000, kSettleMs = 300;  // kCalmMs: no step down this long after the limit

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
    const int q = trial_ ? *trial_ : set_.value_or(auto_);
    return max_ ? std::min(q, *max_) : q;
  }

 private:
  // Over 1 % lost of the frames so far in a kCountMs, at once; over 6 % retried (the auto rate's clean window, D46), which
  // is common in a few frames, only over the whole of kCountMs.
  bool bad(const PowerHeard& h, uint64_t now) {
    delivered_ += h.delivered, lost_ += h.lost, retried_ += h.retried;
    const bool whole = now >= count_until_;
    const bool b = (lost_ >= kFewLost && lost_ * 100 > delivered_ + lost_) || (whole && retried_ * 100 > delivered_ * 6);
    if (whole || b) delivered_ = lost_ = retried_ = 0, count_until_ = now + kCountMs;
    return b;
  }
  void step(const PowerHeard& h, uint64_t now) {
    const int top = max_.value_or(0);
    if (h.dbm) silent_at_ = now + kSilentMs;
    const bool worse = bad(h, now);
    if (set_ || trial_ || now >= silent_at_ || worse) {
      auto_ = top, down_at_ = now + kCalmMs;
    } else if (h.dbm && h.dbm < kWeakDbm) {
      // Readings from before a step up still come after it: until kSettleMs, what is missing counts from where it began.
      if (now >= up_at_) from_ = auto_, up_at_ = now + kSettleMs;
      auto_ = std::min(top, std::max(auto_, from_ + 4 * (kWeakDbm - h.dbm) + kStepQdb));
      down_at_ = std::max(down_at_, now + kDownMs);  // never cuts the calm short
    } else if (h.dbm && h.dbm > kStrongDbm && now >= down_at_) {
      auto_ = std::min(top, std::max(kFloorQdb, auto_ - kStepQdb)), down_at_ = now + kDownMs;
    }
  }

  std::optional<int> set_, max_, trial_;  // set_ none: auto
  int from_ = 0;  // auto_ before its last step up
  int auto_ = 0;  // auto's power; the limit while another one is on
  uint64_t trial_until_ = 0, silent_at_ = 0, down_at_ = 0, count_until_ = 0, up_at_ = 0;
  uint32_t delivered_ = 0, lost_ = 0, retried_ = 0;  // since count_until_ - kCountMs
};

}  // namespace now
