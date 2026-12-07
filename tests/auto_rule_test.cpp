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
    // the one fallen to. At the cap, a fade outside the probation: the next
    // probe kUp windows after its settle window, not a minute.
    for (int k = 0; k < 6; k++) until_probe(r, &t, kClean, 1000), feed(r, &t, kRetried, 1);
    CHECK(r.rung() == 2 && r.holdoff_ms() == AutoRule::kHoldoffMaxMs);
    feed(r, &t, kClean, 1);
    CHECK(feed(r, &t, kSevere, 1) == 0 && r.holdoff_ms() == AutoRule::kUpCleanMs);
    CHECK(until_probe(r, &t, kClean, 1000) == kUp + 1);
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
    CHECK(until_step(r, &t, kClean, 100) == kClimb && r.rung() == 1);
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
  return check_done("auto_rule");
}
