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
// - The settle may end before its window does (settled()): when a judged
//   receipt says the ground heard a frame handed over after the step, the
//   old-rate frames are done (one counter and one chip queue for video and
//   control, aired in order). Only after a failed probe, whose cap did not
//   move. After a step down venc's old bitrate runs at the new MCS (1.5 times
//   the air for one rung, more for a drop) until it follows the cap, about
//   100-250 ms, so those windows stay unjudged as before until BENCH A3
//   measures venc's lag.
// - A fast return after a blip: a drop of two rungs or more (severe, or the
//   link going down) remembers the rung that had held, and the climb back up
//   to it waits kReturnHoldMs of clean windows instead of the hold-off; the
//   probe and the probation are unchanged. The memory ends at that rung, on
//   a one-rung step down (the link going down from rung 1 too), on a failed
//   probe, or kReturnMs after it was set (never extended). A failed return
//   probe leaves the hold-off as it was: the fade outlasted the fast probe,
//   which is no failed climb. Any failed probe ends the probation of the
//   up-step before it (a fast return can probe inside one): the probe has
//   answered for that climb, and the probation must neither undo its
//   doubling nor double again. A second blip within kReturnMs of the last one
//   remembers one rung lower than that one did, so a rung that keeps
//   collapsing is not returned to at speed.
//
// The operator's (2026-12-07): the 2 s climb, the 6-8 % retry band, the
// probe at +1, a hold-off of at most 10 s. BENCH A4 (#87) checks them and the rung edges against the
// fade band. The early settle and the fast return are best guesses for BENCH
// A3 (ARCHITECTURE §9); the operator ruled them on 2026-12-13 (D46).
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
  static constexpr uint64_t kReturnHoldMs = 250, kReturnMs = 10000;  // the fast return: one clean window, for 10 s

  uint8_t rung() const { return rung_; }
  bool probing() const { return probe_; }  // video at rung() + 1's MCS, on rung()'s cap
  uint64_t holdoff_ms() const { return holdoff_ms_; }
  AutoWhy why() const { return why_; }  // of the last change
  // The rung a fast return climbs back to at now_ms; 0: none.
  uint8_t return_rung(uint64_t now_ms) const { return ret_rung_ > rung_ && now_ms < ret_until_ms_ ? ret_rung_ : 0; }

  // The first window after a step down is not judged; it may end early.
  // After a step (settling() after on_window) the caller marks the counter
  // of the last frame handed over, then tells every judged receipt's
  // `highest` (after adding its judgement to the window's sums): true, the
  // settle ended at now_ms, and the caller starts the next window there.
  bool settling() const { return settle_; }
  bool settle_ends(uint64_t now_ms) const { return settle_ && now_ms >= settle_at_ms_; }
  void mark(uint32_t counter) { mark_ = counter; }
  bool heard(uint32_t highest, uint64_t now_ms) {
    if (!settle_ends(now_ms) || highest <= mark_) return false;
    settled(now_ms);
    return true;
  }
  // The settle ended at now_ms: the next window starts there and is judged.
  void settled(uint64_t now_ms) {
    settle_ = false;
    last_ms_ = std::max(last_ms_, now_ms);
  }

  // Whether to end the window now, short of kWindowMs: the link went down
  // above the lowest rung, or a probe's window is severe already.
  bool cut_short(const AutoWindow& w) const { return (!w.up && (rung_ || probe_)) || (probe_ && judged(w) && severe(w)); }

  // The window that ends at now_ms (it began at the last call's); the rung to
  // run from now on, and probing() whether to probe the next one's MCS.
  uint8_t on_window(const AutoWindow& w, uint64_t now_ms) {
    now_ms = std::max(now_ms, last_ms_);  // two threads stamp times
    const uint64_t start = last_ms_ ? last_ms_ : now_ms > kWindowMs ? now_ms - kWindowMs : 0;
    last_ms_ = now_ms;
    // The rung that had held: an up-step still on probation has not. Only a
    // clean window clears up_ms_, so after band or small windows it can
    // outlive the probation: its time decides.
    const uint8_t held = up_ms_ && now_ms - up_ms_ < kUpProbeMs && rung_ ? rung_ - 1 : rung_;
    if (!w.up) {
      if (rung_ || probe_) {
        if (rung_ >= 2)
          arm_return(held, now_ms);
        else
          ret_rung_ = 0;  // one rung
        why_ = AutoWhy::LinkDown;
        down(0, now_ms);
      }
      settle_at_ms_ = UINT64_MAX;  // the first window back: a fresh baseline, not judged (as before)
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
          probe_ = false;
          rung_++;
          up_ms_ = now_ms;
          why_ = AutoWhy::Up;
          if (rung_ >= ret_rung_) ret_rung_ = 0;  // back where it was
        }
        return rung_;
      }
      // A failed climb doubles the hold-off; a fast return's probe that fails
      // only ends the return (the fade outlasted it).
      if (!return_rung(now_ms)) holdoff_ms_ = std::min(holdoff_ms_ * 2, kHoldoffMaxMs);
      ret_rung_ = 0;
      up_ms_ = 0;  // the probe answered for the last up-step
      why_ = AutoWhy::ProbeFail;
      down(rung_, now_ms);  // the MCS back, however badly the probe failed
      return rung_;
    }
    if (bad) {
      clean_since_ms_ = 0;
      if (rung_) {  // a step down: on the lowest rung, the hold-off and a return stay
        holdoff_ms_ = up_ms_ && now_ms - up_ms_ < kUpProbeMs ? std::min(holdoff_ms_ * 2, kHoldoffMaxMs) : kUpCleanMs;
        why_ = blind(w)                                           ? AutoWhy::Blind
               : over(w.lost, sent(w), kLossSeverePermille)       ? AutoWhy::SevereLoss
               : sev                                              ? AutoWhy::SevereRetry
               : over(w.lost, sent(w), kLossDownPermille)         ? AutoWhy::Loss
                                                                  : AutoWhy::Retry;
        const uint8_t to = sev ? 0 : rung_ - 1;
        if (rung_ - to >= 2)
          arm_return(held, now_ms);
        else
          ret_rung_ = 0;  // one rung: the edge moved, not a blip
        down(to, now_ms);
      }
      up_ms_ = 0;
      return rung_;
    }
    if (over(w.retried, w.delivered, kRetryCleanPermille)) {  // in the band: hold, not clean
      clean_since_ms_ = 0;
      return rung_;
    }
    if (up_ms_ && now_ms - up_ms_ >= kUpProbeMs) up_ms_ = 0, holdoff_ms_ = kUpCleanMs;  // the last up held
    if (!clean_since_ms_) clean_since_ms_ = start ? start : 1;
    const uint64_t hold = return_rung(now_ms) ? kReturnHoldMs : holdoff_ms_;
    if (rung_ + 1 < NOW_RUNGS && now_ms - clean_since_ms_ >= hold) {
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

  // A step down to `to`, or a probe's end (to the same rung). Only a
  // probe's settle may end early: its cap did not move.
  void down(uint8_t to, uint64_t now_ms) {
    settle_at_ms_ = to == rung_ ? now_ms : UINT64_MAX;
    rung_ = to;
    probe_ = false;
    clean_since_ms_ = 0;
    settle_ = true;
  }

  // A blip from `held` (a drop of two rungs or more): return to it fast,
  // until kReturnMs after the first blip of a run (never extended); a blip
  // within kReturnMs of the last one, to one rung below what that one set.
  void arm_return(uint8_t held, uint64_t now_ms) {
    uint8_t to = held;
    if (armed_ms_ && now_ms - armed_ms_ < kReturnMs) to = std::min<uint8_t>(to, armed_to_ ? armed_to_ - 1 : 0);
    if (!(ret_rung_ && now_ms < ret_until_ms_)) ret_until_ms_ = now_ms + kReturnMs;
    ret_rung_ = armed_to_ = to;
    armed_ms_ = now_ms;
  }

  uint8_t rung_ = 0;
  bool probe_ = false;
  int probe_ok_ = 0;             // the probe's passing windows so far
  bool settle_ = false;          // a step down since the last judged window
  uint64_t last_ms_ = 0;         // the last window's end; 0: none yet
  uint64_t up_ms_ = 0;           // the last up-step, while it is on probation; 0: none
  uint64_t clean_since_ms_ = 0;  // the first clean window's start since the last bad one or step; 0: none
  uint64_t holdoff_ms_ = kUpCleanMs;
  uint64_t settle_at_ms_ = 0;    // when the settle may end early (settle_ends)
  uint32_t mark_ = 0;            // the counter of the last frame before the step (mark)
  AutoWhy why_ = AutoWhy::None;  // of the last change
  uint8_t ret_rung_ = 0;         // the fast return's rung; 0: none
  uint64_t ret_until_ms_ = 0;    // and when it lapses
  uint8_t armed_to_ = 0;         // the rung the last blip set to return to
  uint64_t armed_ms_ = 0;        // and when; 0: none
};

}  // namespace now
