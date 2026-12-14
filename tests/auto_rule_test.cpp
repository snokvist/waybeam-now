// SPDX-License-Identifier: GPL-2.0-or-later
// The auto mode's rule (D46), without the radio: the climb in two halves (the
// probe at the next rung's MCS, then its cap), down on loss and on retry
// share, the lowest rung on a severe window and while down, the retry band,
// the minimum sample, the doubling hold-off and its cap, never past either
// end, one rung per bad burst.
#include "check.h"
#include "../src/auto_rule.h"

using namespace now;

namespace {
constexpr uint64_t W = AutoRule::kWindowMs;
const AutoWindow kClean{true, 100, 0, 1}, kLossy{true, 98, 2, 0}, kRetried{true, 100, 0, 9},
    kSevere{true, 85, 15, 0}, kFew{true, 30, 10, 10}, kDown{false, 0, 0, 0};
constexpr int kUp = int(AutoRule::kUpCleanMs / W);       // clean windows to a probe: 8
constexpr int kClimb = kUp + AutoRule::kProbeWindows;  // and to the cap: 11

// Feeds `n` windows of `w` from *t on; the rung after the last.
uint8_t feed(AutoRule& r, uint64_t* t, const AutoWindow& w, int n) {
  for (int i = 0; i < n; i++) r.on_window(w, *t += W);
  return r.rung();
}
// Windows of `w` until the rung changes (at most `max`); the windows it took.
int until_step(AutoRule& r, uint64_t* t, const AutoWindow& w, int max) {
  const uint8_t from = r.rung();
  for (int i = 1; i <= max; i++)
    if (r.on_window(w, *t += W) != from) return i;
  return -1;
}
// Windows of `w` until a probe starts (at most `max`); the windows it took.
int until_probe(AutoRule& r, uint64_t* t, const AutoWindow& w, int max) {
  for (int i = 1; i <= max; i++)
    if (r.on_window(w, *t += W), r.probing()) return i;
  return -1;
}
// A rung that held: its up-step's probation over, no probe yet (a band
// window holds the clean run back), the next clean window probes.
void hold(AutoRule& r, uint64_t* t) {
  feed(r, t, AutoWindow{true, 100, 0, 7}, 1);
  feed(r, t, kClean, kUp - 1);
}
// Clean windows until rung `g`.
void climb(AutoRule& r, uint64_t* t, uint8_t g) {
  while (r.rung() < g && until_step(r, t, kClean, 1000) > 0) {
  }
}
}  // namespace

int main() {
  // Up in two halves, from the lowest: kUp clean windows, then the probe (the
  // next rung's MCS on this rung's cap), then after kProbeWindows passing
  // windows the next rung; never past the top, where nothing is probed.
  {
    AutoRule r;
    uint64_t t = 1000;
    CHECK(r.rung() == 0 && until_probe(r, &t, kClean, 100) == kUp && r.rung() == 0);
    CHECK(feed(r, &t, kClean, AutoRule::kProbeWindows - 1) == 0 && r.probing());
    CHECK(feed(r, &t, kClean, 1) == 1 && !r.probing());
    for (int g = 2; g < NOW_RUNGS; g++) CHECK(until_step(r, &t, kClean, 100) == kClimb && r.rung() == g);
    CHECK(feed(r, &t, kClean, 200) == NOW_RUNGS - 1 && !r.probing());
  }
  // A probe window must lose nothing and retry at most 3 %: one that does not
  // ends the probe on the same rung (the MCS back), doubles the hold-off, and
  // its next window is not judged; however badly it failed, even blind.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 1);
    CHECK(until_probe(r, &t, kClean, 100) == kUp);
    CHECK(feed(r, &t, AutoWindow{true, 100, 0, 3}, 1) == 1 && r.probing());  // 3 %: passes
    CHECK(feed(r, &t, AutoWindow{true, 100, 0, 4}, 1) == 1 && !r.probing());  // 4 %: ends it
    CHECK(r.holdoff_ms() == 2 * AutoRule::kUpCleanMs);
    CHECK(feed(r, &t, kLossy, 1) == 1);  // the window after it: not judged
    CHECK(until_probe(r, &t, kClean, 100) == int(r.holdoff_ms() / W));
    CHECK(feed(r, &t, AutoWindow{true, 199, 1, 0}, 1) == 1 && !r.probing());  // one frame lost: ends it
    feed(r, &t, kClean, 1);
    until_probe(r, &t, kClean, 100);
    CHECK(feed(r, &t, kSevere, 1) == 1 && !r.probing());  // severe: still its own rung
    feed(r, &t, kClean, 1);
    until_probe(r, &t, kClean, 1000);
    CHECK(feed(r, &t, AutoWindow{true, 0, 0, 0, 180, 12}, 1) == 1 && !r.probing());  // nothing came back
    // A small window neither passes nor ends a probe.
    climb(r, &t, 2);
    CHECK(until_probe(r, &t, kClean, 1000) > 0);
    CHECK(feed(r, &t, kFew, 20) == 2 && r.probing());
    CHECK(feed(r, &t, kClean, AutoRule::kProbeWindows) == 3);
  }
  // Down at once on loss over 1 % and on a retry share over 8 %, the window
  // after a step up judged, the one after a step down not; 1 % loss and 8 %
  // retried are not over. A lasting fault takes a rung every second window.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 3);
    CHECK(feed(r, &t, kLossy, 1) == 2);  // the window right after the up-step
    CHECK(feed(r, &t, kLossy, 1) == 2 && feed(r, &t, kLossy, 1) == 1);
    feed(r, &t, kClean, 1);
    CHECK(feed(r, &t, AutoWindow{true, 99, 1, 0}, 1) == 1 && feed(r, &t, AutoWindow{true, 100, 0, 8}, 1) == 1);
    CHECK(feed(r, &t, kRetried, 1) == 0 && feed(r, &t, kLossy, 5) == 0);
  }
  // A severe window, over 10 % lost or 50 % retried, goes to the lowest rung at once.
  {
    for (const AutoWindow& sev : {kSevere, AutoWindow{true, 100, 0, 51}}) {
      AutoRule r;
      uint64_t t = 1000;
      climb(r, &t, 4);
      feed(r, &t, kClean, 3);
      CHECK(feed(r, &t, sev, 1) == 0);
    }
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 4);
    feed(r, &t, kClean, 3);
    CHECK(feed(r, &t, AutoWindow{true, 90, 10, 0}, 1) == 3);  // 10 %: one rung
  }
  // The retry band: over 6 % up to 8 % holds the rung and starts the clean
  // run again; 6 % is clean.
  {
    AutoRule r;
    uint64_t t = 1000;
    const AutoWindow k6{true, 100, 0, 6}, k7{true, 100, 0, 7};
    CHECK(until_probe(r, &t, k6, 100) == kUp);
    climb(r, &t, 1);
    CHECK(feed(r, &t, k7, 50) == 1 && !r.probing());  // the band never climbs
    CHECK(feed(r, &t, kClean, kUp - 1) == 1 && feed(r, &t, k7, 1) == 1 && !r.probing());
    CHECK(until_probe(r, &t, kClean, 100) == kUp);  // the clean run started again
  }
  // Handed to the radio and fewer than half judged while the receipts came:
  // nothing arrived, the lowest rung. Half or more, judged as usual; few
  // handed, too few to judge; few receipts, a late uplink, not judged.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 3);  // its clean run starts with the first judged window below
    CHECK(feed(r, &t, AutoWindow{true, 0, 0, 0, 40, 12}, 5) == 3);
    CHECK(feed(r, &t, AutoWindow{true, 0, 0, 0, 180, 5}, 5) == 3);
    CHECK(feed(r, &t, AutoWindow{true, 90, 0, 1, 180, 12}, 1) == 3);
    CHECK(feed(r, &t, AutoWindow{true, 89, 0, 1, 180, 6}, 1) == 0);
  }
  // Too few frames to judge (a venc pause), or none: neither clean nor bad.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 2);
    CHECK(feed(r, &t, kFew, 30) == 2 && feed(r, &t, AutoWindow{true, 0, 0, 0}, 30) == 2);
    AutoRule s;
    feed(s, &t, kClean, kUp - 1);
    CHECK(feed(s, &t, kFew, 50) == 0 && !s.probing());
    CHECK(feed(s, &t, kClean, 1) == 0 && s.probing());  // the clean run held across them
  }
  // Windows of any length: the next starts where the last ended (the first,
  // kWindowMs before its end).
  {
    AutoRule s;
    const uint64_t u = 1000;
    s.on_window(kClean, u);
    s.on_window(kClean, u - W + AutoRule::kUpCleanMs - 1);
    CHECK(!s.probing());
    s.on_window(kClean, u - W + AutoRule::kUpCleanMs);
    CHECK(s.probing());
  }
  // A failed climb doubles the hold-off, up to its cap: a probe that fails,
  // or an up-step that fails within its probation. One that holds puts it back.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 1);
    CHECK(r.holdoff_ms() == AutoRule::kUpCleanMs);
    uint64_t hold = AutoRule::kUpCleanMs;
    for (int k = 0; k < 6; k++) {  // probes that fail
      CHECK(until_probe(r, &t, kClean, 1000) == int(hold / W) + (k > 0));  // after the first, a settle window
      CHECK(feed(r, &t, kRetried, 1) == 1 && !r.probing());
      hold = std::min(hold * 2, AutoRule::kHoldoffMaxMs);
      CHECK(r.holdoff_ms() == hold);
    }
    CHECK(r.holdoff_ms() == AutoRule::kHoldoffMaxMs);
    // An up-step that fails 1 s after it: doubles too (here: stays at the cap).
    CHECK(until_step(r, &t, kClean, 1000) > 0 && r.rung() == 2);
    CHECK(feed(r, &t, kClean, 3) == 2 && feed(r, &t, kLossy, 1) == 1 && r.holdoff_ms() == AutoRule::kHoldoffMaxMs);
    // One that holds through its probation puts it back.
    CHECK(until_step(r, &t, kClean, 1000) > 0 && r.rung() == 2);
    feed(r, &t, kClean, int(AutoRule::kUpProbeMs / W));
    CHECK(r.holdoff_ms() == AutoRule::kUpCleanMs);
    // So does any other step down: the hold-off is about the rung tried, not
    // the one fallen to. At the cap, a fade outside the probation: the
    // hold-off back to kUpCleanMs, and (a drop of two rungs) a fast return:
    // the probe one clean window after its settle window, not a minute.
    for (int k = 0; k < 6; k++) until_probe(r, &t, kClean, 1000), feed(r, &t, kRetried, 1);
    CHECK(r.rung() == 2 && r.holdoff_ms() == AutoRule::kHoldoffMaxMs);
    feed(r, &t, kClean, 1);
    CHECK(feed(r, &t, kSevere, 1) == 0 && r.holdoff_ms() == AutoRule::kUpCleanMs && r.return_rung(t) == 2);
    CHECK(until_probe(r, &t, kClean, 1000) == 2);
  }
  // A failure after the probation is an ordinary down: no doubling. (The
  // probation ends as the next probe could start: a band window delays it.)
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 1);
    feed(r, &t, AutoWindow{true, 100, 0, 7}, 1);
    CHECK(feed(r, &t, kClean, int(AutoRule::kUpProbeMs / W) - 1) == 1 && !r.probing());
    CHECK(feed(r, &t, kLossy, 1) == 0 && r.holdoff_ms() == AutoRule::kUpCleanMs);
  }
  // Link down: the lowest rung at once, a probe ended, and the climb starts
  // again after it. An up-step on probation is gone with it: a bad window
  // after the link is back does not double the hold-off.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 3);
    CHECK(feed(r, &t, kDown, 1) == 0 && feed(r, &t, kDown, 20) == 0);
    CHECK(feed(r, &t, kClean, 1) == 0 && feed(r, &t, kLossy, 1) == 0 && r.holdoff_ms() == AutoRule::kUpCleanMs);
    // From rung 3 on its probation: a fast return to 2, the rung that had held.
    CHECK(r.return_rung(t) == 2 && until_step(r, &t, kClean, 100) == 1 + AutoRule::kProbeWindows && r.rung() == 1);
    CHECK(until_probe(r, &t, kClean, 100) > 0 && feed(r, &t, kDown, 1) == 0 && !r.probing());
  }
  // On the lowest rung a bad window steps nowhere: the hold-off a failed
  // probe doubled stays (only a step down puts it back).
  {
    AutoRule r;
    uint64_t t = 1000;
    CHECK(until_probe(r, &t, kClean, 100) == kUp && feed(r, &t, kLossy, 1) == 0 && !r.probing());
    CHECK(feed(r, &t, kClean, 1) == 0 && r.holdoff_ms() == 2 * AutoRule::kUpCleanMs);  // the settle window
    CHECK(feed(r, &t, kLossy, 1) == 0 && r.holdoff_ms() == 2 * AutoRule::kUpCleanMs);
  }
  // cut_short: a window ends early when the link goes down above the lowest
  // rung, or a probe's window is severe already (a rate that fails costs
  // pictures); not for a lossy probe window, nor too few frames, nor on the
  // lowest rung without a probe, nor a severe window outside a probe.
  {
    AutoRule r;
    uint64_t t = 1000;
    CHECK(!r.cut_short(kDown) && !r.cut_short(kSevere));
    CHECK(until_probe(r, &t, kClean, 100) == kUp);
    CHECK(r.cut_short(kDown) && r.cut_short(kSevere) && !r.cut_short(kLossy) && !r.cut_short(kClean));
    CHECK(!r.cut_short(AutoWindow{true, 20, 10, 0}) && r.cut_short(AutoWindow{true, 0, 0, 0, 60, 6}));
    r.on_window(kSevere, t += W / 2);  // the short window ends the probe as a full one does
    CHECK(r.rung() == 0 && !r.probing() && r.holdoff_ms() == 2 * AutoRule::kUpCleanMs);
    climb(r, &t, 2);
    CHECK(r.cut_short(kDown) && !r.cut_short(kSevere) && feed(r, &t, kDown, 1) == 0);
  }
  // Why each change happened, for the log line.
  {
    AutoRule r;
    uint64_t t = 1000;
    CHECK(r.why() == AutoWhy::None && until_probe(r, &t, kClean, 100) == kUp && r.why() == AutoWhy::Probe);
    CHECK(feed(r, &t, kClean, AutoRule::kProbeWindows) == 1 && r.why() == AutoWhy::Up);
    hold(r, &t);
    CHECK(feed(r, &t, kLossy, 1) == 0 && r.why() == AutoWhy::Loss);
    climb(r, &t, 1), hold(r, &t);
    CHECK(feed(r, &t, kRetried, 1) == 0 && r.why() == AutoWhy::Retry);
    climb(r, &t, 1), until_probe(r, &t, kClean, 100);
    CHECK(feed(r, &t, kRetried, 1) == 1 && r.why() == AutoWhy::ProbeFail);
    const struct {
      AutoWindow w;
      AutoWhy why;
    } sev[] = {{kSevere, AutoWhy::SevereLoss}, {AutoWindow{true, 100, 0, 51}, AutoWhy::SevereRetry},
               {AutoWindow{true, 0, 0, 0, 180, 12}, AutoWhy::Blind}, {kDown, AutoWhy::LinkDown}};
    for (const auto& c : sev) {
      AutoRule s;
      uint64_t u = 1000;
      climb(s, &u, 2), hold(s, &u);
      CHECK(feed(s, &u, c.w, 1) == 0 && s.why() == c.why);
    }
  }
  // A fast return after a blip from a rung that held: back up to it with one
  // clean window before each probe, the probe and its gate unchanged, no
  // probation on its up-steps; then the usual hold-off above it.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 3), hold(r, &t);  // 3 held (its probation is over)
    CHECK(feed(r, &t, kSevere, 1) == 0 && r.return_rung(t) == 3);
    feed(r, &t, kClean, 1);  // the settle window
    for (int g = 1; g <= 3; g++) CHECK(until_step(r, &t, kClean, 100) == 1 + AutoRule::kProbeWindows && r.rung() == g);
    CHECK(r.return_rung(t) == 0 && until_probe(r, &t, kClean, 100) == kUp);  // there: the usual pace
    // A return's up-step has no probation: a bad window right after it is an
    // ordinary step down, no doubling.
    AutoRule p;
    climb(p, &t, 2), hold(p, &t), feed(p, &t, kSevere, 1), feed(p, &t, kClean, 1);
    CHECK(until_step(p, &t, kClean, 100) > 0 && p.rung() == 1 && p.return_rung(t) == 2);
    CHECK(feed(p, &t, kLossy, 1) == 0 && p.holdoff_ms() == AutoRule::kUpCleanMs && p.return_rung(t) == 0);
    // A return's last up-step (to the held rung) has none either.
    AutoRule q;
    climb(q, &t, 1), hold(q, &t), climb(q, &t, 2), hold(q, &t), feed(q, &t, kSevere, 1), feed(q, &t, kClean, 1);
    climb(q, &t, 2);
    CHECK(q.return_rung(t) == 0 && feed(q, &t, kLossy, 1) == 1 && q.holdoff_ms() == AutoRule::kUpCleanMs);
  }
  // The rung that held: an up-step on probation has not (the one below it
  // is remembered), nor has one whose probation the retry band outlived
  // (its time decides, not a clean window).
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 3);  // on probation
    CHECK(feed(r, &t, kSevere, 1) == 0 && r.return_rung(t) == 2);
    AutoRule b;
    climb(b, &t, 3), feed(b, &t, AutoWindow{true, 100, 0, 7}, int(AutoRule::kUpProbeMs / W) + 2);
    CHECK(feed(b, &t, kSevere, 1) == 0 && b.return_rung(t) == 3);
  }
  // What ends a return: a one-rung step (the link going down from rung 1
  // too), a failed probe (no doubling: the fade outlasted it), or kReturnMs
  // after the blip; not a bad window on the lowest rung (venc still
  // following); and a blip from rung 1 arms none.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 3), hold(r, &t);
    CHECK(feed(r, &t, kSevere, 1) == 0 && r.return_rung(t) == 3);
    feed(r, &t, kClean, 1);
    CHECK(feed(r, &t, kLossy, 1) == 0 && r.return_rung(t) == 3);  // the lowest rung's bad window
    CHECK(until_step(r, &t, kClean, 100) == 1 + AutoRule::kProbeWindows && r.rung() == 1);
    CHECK(feed(r, &t, kLossy, 1) == 0 && r.return_rung(t) == 0);  // a one-rung step: gone
    AutoRule k;
    climb(k, &t, 3), hold(k, &t), feed(k, &t, kSevere, 1), feed(k, &t, kClean, 1);
    CHECK(until_step(k, &t, kClean, 100) > 0 && k.rung() == 1 && k.return_rung(t) == 3);
    CHECK(feed(k, &t, kDown, 1) == 0 && k.return_rung(t) == 0);  // the link down from rung 1
    AutoRule p;
    climb(p, &t, 3), hold(p, &t), feed(p, &t, kSevere, 1), feed(p, &t, kClean, 1);
    CHECK(p.return_rung(t) == 3 && until_probe(p, &t, kClean, 100) == 1);
    CHECK(feed(p, &t, kRetried, 1) == 0 && p.return_rung(t) == 0 && p.holdoff_ms() == AutoRule::kUpCleanMs);
    AutoRule e;
    climb(e, &t, 3), hold(e, &t), feed(e, &t, kSevere, 1);
    CHECK(e.return_rung(t) == 3 && e.return_rung(t + AutoRule::kReturnMs - 1) == 3 && e.return_rung(t + AutoRule::kReturnMs) == 0);
    feed(e, &t, kFew, int(AutoRule::kReturnMs / W));  // a long venc pause: the return lapses
    CHECK(e.return_rung(t) == 0 && until_probe(e, &t, kClean, 100) == kUp);
    AutoRule o;
    climb(o, &t, 1), hold(o, &t);
    CHECK(feed(o, &t, kSevere, 1) == 0 && o.return_rung(t) == 0);
  }
  // Repeat blips within kReturnMs of the last: at most one rung below the
  // last blip's rung, the 10 s from the latest; the chain ends at none.
  // Longer apart: as from the start.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 4), hold(r, &t);
    CHECK(feed(r, &t, kSevere, 1) == 0 && r.return_rung(t) == 4);
    feed(r, &t, kClean, 1), climb(r, &t, 4), hold(r, &t);  // back at 4 (it held) within 10 s
    CHECK(feed(r, &t, kSevere, 1) == 0 && r.return_rung(t) == 3);  // 4 - 1
    const uint64_t second = t;
    CHECK(r.return_rung(second + AutoRule::kReturnMs - 1) == 3 && r.return_rung(second + AutoRule::kReturnMs) == 0);
    feed(r, &t, kClean, 1), climb(r, &t, 2);
    CHECK(feed(r, &t, kDown, 1) == 0 && r.return_rung(t) == 2);  // 2 held (a return's up-step): min(2, 3 - 1)
    feed(r, &t, kClean, 1), climb(r, &t, 2);
    CHECK(feed(r, &t, kDown, 1) == 0 && r.return_rung(t) == 1);
    feed(r, &t, kClean, 1), climb(r, &t, 2);
    CHECK(feed(r, &t, kDown, 1) == 0 && r.return_rung(t) == 0);  // 1 - 1: none
    AutoRule s;
    climb(s, &t, 4), hold(s, &t), feed(s, &t, kSevere, 1), feed(s, &t, kClean, 1);
    climb(s, &t, 4), feed(s, &t, kClean, int(AutoRule::kReturnMs / W));
    CHECK(feed(s, &t, kSevere, 1) == 0 && s.return_rung(t) == 4);
  }
  // Edges: a return that ended early remembers the rung it ended on, so a
  // blip within kReturnMs returns at most one below it (none after one that
  // ended on the lowest rung); on the lowest rung the link going down keeps
  // a return, unless it ends a probe there; a return probe still running
  // when the return lapses fails as an ordinary one (the hold-off doubles).
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 4), hold(r, &t), feed(r, &t, kSevere, 1), feed(r, &t, kClean, 1);
    climb(r, &t, 2);
    CHECK(r.return_rung(t) == 4 && until_probe(r, &t, kClean, 10) == 1 && feed(r, &t, kRetried, 1) == 2);  // ended on 2
    feed(r, &t, kClean, 1), climb(r, &t, 3);
    CHECK(feed(r, &t, kSevere, 1) == 0 && r.return_rung(t) == 1);  // 2 - 1, though 3 was left
    AutoRule z;
    climb(z, &t, 3), hold(z, &t), feed(z, &t, kSevere, 1), feed(z, &t, kClean, 1);
    CHECK(until_probe(z, &t, kClean, 10) == 1 && feed(z, &t, kRetried, 1) == 0 && z.return_rung(t) == 0);  // ended on 0
    feed(z, &t, kClean, 1), climb(z, &t, 2);
    CHECK(feed(z, &t, kSevere, 1) == 0 && z.return_rung(t) == 0);  // none
    AutoRule d;
    climb(d, &t, 3), hold(d, &t), feed(d, &t, kSevere, 1);
    CHECK(feed(d, &t, kDown, 2) == 0 && d.return_rung(t) == 3);  // down on the lowest rung: kept
    feed(d, &t, kClean, 1);
    CHECK(until_probe(d, &t, kClean, 10) == 1 && feed(d, &t, kDown, 1) == 0 && d.return_rung(t) == 0);  // a probe ended
    AutoRule l;
    climb(l, &t, 3), hold(l, &t), feed(l, &t, kSevere, 1), feed(l, &t, kClean, 1);
    CHECK(until_probe(l, &t, kClean, 10) == 1);
    feed(l, &t, kFew, int(AutoRule::kReturnMs / W));  // the return lapses during the probe
    CHECK(l.probing() && feed(l, &t, kRetried, 1) == 0 && l.holdoff_ms() == 2 * AutoRule::kUpCleanMs);
  }
  // A return at real window lengths (about 300 ms: the 100 ms tick after
  // kWindowMs): one clean window and the probe's three per rung.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 3), hold(r, &t), feed(r, &t, kSevere, 1);
    int windows = 0;
    while (r.rung() < 3 && windows < 100) r.on_window(kClean, t += 300), windows++;
    CHECK(r.rung() == 3 && windows == 1 + 3 * (1 + AutoRule::kProbeWindows));  // settle, then 4 a rung: 3.9 s
  }
  // A floor (AutoRule(floor), auto at 100 fps): the rule starts on it and
  // never goes below it. A severe window and the link going down step to
  // it; on it a bad window steps nowhere; the climb and the probe are as
  // from the lowest rung; a fast return needs a drop of two rungs to it.
  {
    AutoRule r(1);
    uint64_t t = 1000;
    CHECK(r.floor() == 1 && r.rung() == 1 && !r.probing() && !r.cut_short(kDown));
    CHECK(feed(r, &t, kSevere, 3) == 1 && feed(r, &t, kLossy, 3) == 1 && feed(r, &t, kDown, 3) == 1);
    CHECK(r.why() == AutoWhy::None && r.return_rung(t) == 0);  // nothing stepped
    CHECK(until_probe(r, &t, kClean, 100) == kUp && r.rung() == 1 && r.cut_short(kDown));  // a probe on the floor ends with the link
    CHECK(feed(r, &t, kClean, AutoRule::kProbeWindows) == 2);
    CHECK(feed(r, &t, kLossy, 1) == 1 && r.why() == AutoWhy::Loss);  // one rung down, to the floor
    climb(r, &t, 2), hold(r, &t);
    CHECK(feed(r, &t, kSevere, 1) == 1 && r.why() == AutoWhy::SevereLoss && r.return_rung(t) == 0);  // one rung: no blip
    climb(r, &t, 4), hold(r, &t);
    CHECK(r.cut_short(kDown) && feed(r, &t, kDown, 1) == 1 && r.why() == AutoWhy::LinkDown && r.return_rung(t) == 4);
    int windows = 0;
    while (r.rung() < 4 && windows < 100) r.on_window(kClean, t += 300), windows++;
    CHECK(r.rung() == 4 && windows == 1 + 3 * (1 + AutoRule::kProbeWindows));  // the fast return, from the floor
    hold(r, &t);
    CHECK(feed(r, &t, kSevere, 1) == 1 && r.return_rung(t) == 3);  // a blip again within kReturnMs: one rung below
    feed(r, &t, kClean, 1);  // the settle window
    for (int i = 0; i < 200 && r.rung() < 3; i++) r.on_window(kClean, t += W);
    hold(r, &t);
    CHECK(r.rung() == 3 && feed(r, &t, kSevere, 1) == 1 && r.return_rung(t) == 2);
    for (int i = 0; i < 200 && r.rung() < 2; i++) r.on_window(kClean, t += W);
    hold(r, &t);
    CHECK(r.rung() == 2 && feed(r, &t, kSevere, 1) == 1 && r.return_rung(t) == 0);  // bounded at the floor
    CHECK(feed(r, &t, kClean, 400) == NOW_RUNGS - 1);  // and up to the top again
    CHECK(AutoRule(NOW_RUNGS).floor() == 0 && AutoRule(NOW_RUNGS - 1).rung() == NOW_RUNGS - 1);
    AutoRule top(NOW_RUNGS - 1);  // the floor on the top rung: nothing to probe, nowhere to step
    CHECK(feed(top, &t, kClean, 50) == NOW_RUNGS - 1 && !top.probing() && feed(top, &t, kSevere, 2) == NOW_RUNGS - 1);
  }
  return check_done("auto_rule");
}
