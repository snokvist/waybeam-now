// SPDX-License-Identifier: GPL-2.0-or-later
// D46: the auto mode's rule, without the radio. A camera in auto feeds it one
// window of its receipts' judgements (sender.h) about every kWindowMs (now_link
// closes it at the first 100 ms statement tick after that: about 300 ms) and
// sets the rung and probe it answers (Link::set_rung). tests/auto_rule_test.cpp.
//
// - Down one rung at once when a window's loss passes 1 % or its retry share
//   passes 8 %; to the lowest at once when its loss passes 10 % or its retry
//   share 50 %. The first window after a step down is not judged: receipts
//   come after their frames, so it still counts frames sent at the old rate.
// - A window of fewer than kMinFrames judged frames is neither clean nor bad
//   (a venc pause; its clean run stands), unless at least kMinFrames were
//   handed to the radio and fewer than half judged while kMinReceipts
//   receipts came (so the ground hears, and says nothing arrived): as severe
//   as it gets. Without the receipts it is a late uplink, not a blackout.
//   One is clean with no loss over 1 % and at most 6 %
//   retried; between 6 and 8 % it holds the rung and the clean run starts
//   again.
// - Up in two halves, after the hold-off of clean windows (kUpCleanMs at
//   first): the probe first, video at the next rung's MCS on this rung's cap
//   and datagram, so real video tries the rate at about 2/3 of the airtime;
//   then, after kProbeWindows windows each with nothing lost and at most 3 %
//   retried, the next rung's cap. A probe window short of that ends the
//   probe on its own rung (the MCS back; the next judged window there says
//   how bad the rung is) and doubles the hold-off, as does an up-step that
//   fails within kUpProbeMs, up to kHoldoffMaxMs. An up-step that holds, any
//   other step down and the link going down put it back: it is about the
//   rung just tried. A probe whose window is severe already ends on the next
//   100 ms tick (cut_short): a rate that fails costs pictures.
// - Link down: the lowest rung, at once (cut_short). Blind video goes at MCS1 in auto (D23), and
//   only the lowest rung's cap fits it; the climb starts again from there.
// - The lowest rung is the first unless the rule is made with a floor
//   (AutoRule(floor), now_auto_floor, 0 in both autos today: the rungs below
//   it are never run, and blind video goes at the floor's MCS). Everything said of
//   the lowest rung here is said of the floor.
// - A fast return after a blip: a drop of two rungs or more (severe, or the
//   link going down) remembers the rung that had held (an up-step still on
//   probation has not), and the climb back up to it waits one clean window
//   before each probe instead of the hold-off. The probe's gate
//   is unchanged; an up-step of the return has no probation (its rung held
//   before the blip), and its probe failing does not double the hold-off
//   (the fade outlasted it). The return ends at its rung, on a one-rung step
//   down (the link going down from the second rung too), on a failed probe
//   (the link going down during a probe on the lowest rung too), or
//   kReturnMs after the latest blip; not on the lowest rung otherwise (a bad
//   window or the link going down there steps nowhere). A return that ended
//   early remembers the rung it ended on. A blip within kReturnMs of the last
//   remembers at most one rung below the rung remembered then, so a rung that
//   keeps collapsing is not returned to at speed, and the chain is bounded
//   (a return that ended on the lowest rung leaves the next blip none). A
//   return probe still running when the return lapses counts as an ordinary
//   probe.
//
// The operator's (2026-12-07): the 2 s climb, the 6-8 % retry band, the
// probe at +1, a hold-off of at most 10 s; and (2026-12-13) the fast
// return. BENCH A4 (#87) checks them and the rung edges against the fade
// band, BENCH A3 the return.
#pragma once
#include <algorithm>
#include <cstdint>

#include "now/statement.h"

namespace now {

// Why the rung or probe last changed (the camera's `rung` log line).
enum class AutoWhy : uint8_t { None, LinkDown, Blind, SevereLoss, SevereRetry, Loss, Retry, ProbeFail, Probe, Up };
inline const char* auto_why_name(AutoWhy w) {
  switch (w) {
    case AutoWhy::LinkDown: return "link_down";
    case AutoWhy::Blind: return "blind";
    case AutoWhy::SevereLoss: return "severe_loss";
    case AutoWhy::SevereRetry: return "severe_retry";
    case AutoWhy::Loss: return "loss";
    case AutoWhy::Retry: return "retry";
    case AutoWhy::ProbeFail: return "probe_fail";
    case AutoWhy::Probe: return "probe";
    case AutoWhy::Up: return "up";
    default: return "none";
  }
}

struct AutoWindow {
  bool up = false;  // the link, at the window's end
  uint32_t delivered = 0, lost = 0, retried = 0;  // summed Judgements
  uint32_t handed = 0;    // DATA frames handed to the radio in the window
  uint32_t receipts = 0;  // receipts heard in it
};

class AutoRule {
 public:
  static constexpr uint64_t kWindowMs = 250;
  static constexpr uint32_t kMinFrames = 50, kMinReceipts = 6;  // a receipt every 25 ms: about 12 a window
  static constexpr uint32_t kLossDownPermille = 10, kRetryDownPermille = 80;       // over: down one
  static constexpr uint32_t kLossSeverePermille = 100, kRetrySeverePermille = 500;  // over: the lowest
  static constexpr uint32_t kRetryCleanPermille = 60;                               // at most: clean
  static constexpr uint32_t kProbePassPermille = 30;                                // a probe window, at most
  static constexpr int kProbeWindows = 3;
  static constexpr uint64_t kUpCleanMs = 2000, kUpProbeMs = 2000, kHoldoffMaxMs = 10000;  // flights are 3-6 min
  static constexpr uint64_t kReturnMs = 10000;  // the fast return lapses this long after the latest blip

  // `floor`: the lowest rung, an index into now_rungs (one that is no rung counts as 0).
  explicit AutoRule(uint8_t floor = 0) : floor_(floor < NOW_RUNGS ? floor : 0), rung_(floor_) {}

  uint8_t rung() const { return rung_; }
  uint8_t floor() const { return floor_; }
  bool probing() const { return probe_; }  // video at rung() + 1's MCS, on rung()'s cap
  uint64_t holdoff_ms() const { return holdoff_ms_; }
  AutoWhy why() const { return why_; }  // of the last change
  // The rung a fast return climbs back to at now_ms; 0: none.
  uint8_t return_rung(uint64_t now_ms) const { return returning(now_ms) ? ret_rung_ : 0; }

  // Whether to end the window now, short of kWindowMs: the link went down
  // above the lowest rung, or a probe's window is severe already.
  bool cut_short(const AutoWindow& w) const {
    return (!w.up && (rung_ > floor_ || probe_)) || (probe_ && judged(w) && severe(w));
  }

  // The window that ends at now_ms (it began at the last call's); the rung to
  // run from now on, and probing() whether to probe the next one's MCS.
  uint8_t on_window(const AutoWindow& w, uint64_t now_ms) {
    const uint64_t start = last_ms_ ? last_ms_ : now_ms > kWindowMs ? now_ms - kWindowMs : 0;
    last_ms_ = now_ms;
    if (!w.up) {
      if (rung_ > floor_ || probe_) {
        why_ = AutoWhy::LinkDown;
        step_down(floor_, now_ms);
      }
      clean_since_ms_ = 0;
      up_ms_ = 0;  // the up-step, if on probation, is undone already
      holdoff_ms_ = kUpCleanMs;
      return rung_;
    }
    if (settle_) {  // the first window after a step down: not judged
      settle_ = false;
      return rung_;
    }
    if (!judged(w)) return rung_;  // too few to judge: neither clean nor bad
    const bool sev = severe(w);
    const bool bad = sev || over(w.lost, sent(w), kLossDownPermille) || over(w.retried, w.delivered, kRetryDownPermille);
    if (probe_) {
      if (!sev && !w.lost && !over(w.retried, w.delivered, kProbePassPermille)) {
        if (++probe_ok_ == kProbeWindows) {  // the rate held: the cap follows it
          up_ms_ = returning(now_ms) ? 0 : now_ms;  // a return's rung held before the blip: no probation
          probe_ = false;
          rung_++;
          why_ = AutoWhy::Up;
        }
        return rung_;
      }
      // A failed climb doubles the hold-off; a failed return probe only ends
      // the return (the fade outlasted it).
      if (!returning(now_ms)) holdoff_ms_ = std::min(holdoff_ms_ * 2, kHoldoffMaxMs);
      ret_rung_ = std::min(ret_rung_, rung_);
      why_ = AutoWhy::ProbeFail;
      down(rung_);  // the MCS back, however badly the probe failed
      return rung_;
    }
    if (bad) {
      clean_since_ms_ = 0;
      if (rung_ > floor_) {  // a step down: on the lowest rung, the hold-off stays
        holdoff_ms_ = on_probation(now_ms) ? std::min(holdoff_ms_ * 2, kHoldoffMaxMs) : kUpCleanMs;
        why_ = blind(w)                                     ? AutoWhy::Blind
               : over(w.lost, sent(w), kLossSeverePermille) ? AutoWhy::SevereLoss
               : sev                                        ? AutoWhy::SevereRetry
               : over(w.lost, sent(w), kLossDownPermille)   ? AutoWhy::Loss
                                                            : AutoWhy::Retry;
        step_down(sev ? floor_ : rung_ - 1, now_ms);
      }
      up_ms_ = 0;
      return rung_;
    }
    if (over(w.retried, w.delivered, kRetryCleanPermille)) {  // in the band: hold, not clean
      clean_since_ms_ = 0;
      return rung_;
    }
    if (up_ms_ && !on_probation(now_ms)) up_ms_ = 0, holdoff_ms_ = kUpCleanMs;  // the last up held
    if (!clean_since_ms_) clean_since_ms_ = start ? start : 1;
    // Returning, one clean window will do (a window is at least kWindowMs).
    if (rung_ + 1 < NOW_RUNGS && (returning(now_ms) || now_ms - clean_since_ms_ >= holdoff_ms_)) {
      probe_ = true;
      probe_ok_ = 0;
      clean_since_ms_ = 0;
      why_ = AutoWhy::Probe;
    }
    return rung_;
  }

 private:
  static bool over(uint64_t n, uint64_t of, uint32_t permille) { return n * 1000 > permille * of; }
  static uint64_t sent(const AutoWindow& w) { return uint64_t(w.delivered) + w.lost; }
  // Heard, and nothing arrived.
  static bool blind(const AutoWindow& w) {
    return w.handed >= kMinFrames && w.receipts >= kMinReceipts && sent(w) * 2 < w.handed;
  }
  static bool judged(const AutoWindow& w) { return sent(w) >= kMinFrames || blind(w); }
  static bool severe(const AutoWindow& w) {
    return blind(w) || over(w.lost, sent(w), kLossSeverePermille) || over(w.retried, w.delivered, kRetrySeverePermille);
  }

  void down(uint8_t to) {
    rung_ = to;
    probe_ = false;
    clean_since_ms_ = 0;
    settle_ = true;
  }

  bool returning(uint64_t now_ms) const { return rung_ < ret_rung_ && now_ms - ret_ms_ < kReturnMs; }
  // The last up-step is still on probation (up_ms_ != 0 implies rung_ > floor_).
  // Only a clean window clears up_ms_, so it can outlive the probation: its time decides.
  bool on_probation(uint64_t now_ms) const { return up_ms_ && now_ms - up_ms_ < kUpProbeMs; }

  // A step down to `to`. A drop of two rungs or more is a blip: return fast
  // to the rung that had held (an up-step on probation has not), or within
  // kReturnMs of the last blip to at most one rung below the one remembered
  // then. A one-rung step ends a return.
  void step_down(uint8_t to, uint64_t now_ms) {
    if (rung_ - to >= 2) {
      const uint8_t held = on_probation(now_ms) ? rung_ - 1 : rung_;
      const bool recent = ret_ms_ && now_ms - ret_ms_ < kReturnMs;
      ret_rung_ = recent ? std::min<uint8_t>(held, ret_rung_ > floor_ ? ret_rung_ - 1 : floor_) : held;
      ret_ms_ = now_ms;
    } else {
      ret_rung_ = std::min(ret_rung_, to);
    }
    down(to);
  }

  uint8_t floor_ = 0;            // the lowest rung
  uint8_t rung_ = 0;
  bool probe_ = false;
  int probe_ok_ = 0;             // the probe's passing windows so far
  bool settle_ = false;          // a step down since the last judged window
  uint64_t last_ms_ = 0;         // the last window's end; 0: none yet
  uint64_t up_ms_ = 0;           // the last up-step, while it is on probation; 0: none
  uint64_t clean_since_ms_ = 0;  // the first clean window's start since the last bad one or step; 0: none
  uint64_t holdoff_ms_ = kUpCleanMs;
  AutoWhy why_ = AutoWhy::None;  // of the last change
  uint8_t ret_rung_ = 0;         // the fast return's rung (returning: while above rung_)
  uint64_t ret_ms_ = 0;          // the latest blip; 0: none
};

}  // namespace now
