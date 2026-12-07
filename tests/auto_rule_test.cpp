// SPDX-License-Identifier: GPL-2.0-or-later
// The auto mode's rule (D46), without the radio: down on loss and on retry
// share, up after the hold-off, the doubling hold-off and its cap, the lowest
// rung while down, never past either end, one rung per bad burst, the retry
// band.
#include "check.h"
#include "../src/auto_rule.h"

using namespace now;

namespace {
constexpr uint64_t W = AutoRule::kWindowMs;
const AutoWindow kClean{true, 100, 0, 1}, kLossy{true, 98, 2, 0}, kRetried{true, 100, 0, 11}, kDown{false, 0, 0, 0};
constexpr int kUp = int(AutoRule::kUpCleanMs / W);  // clean windows to an up-step: 8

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
// Clean windows until rung `g`.
void climb(AutoRule& r, uint64_t* t, uint8_t g) {
  while (r.rung() < g && until_step(r, t, kClean, 1000) > 0) {
  }
}
}  // namespace

int main() {
  // Up one rung per hold-off of clean windows, from the lowest: the first
  // after kUp, each later one a window more (the window after a step is not
  // judged); never past the top.
  {
    AutoRule r;
    uint64_t t = 1000;
    CHECK(r.rung() == 0 && until_step(r, &t, kClean, 100) == kUp && r.rung() == 1);
    for (int g = 2; g < NOW_RUNGS; g++) CHECK(until_step(r, &t, kClean, 100) == kUp + 1 && r.rung() == g);
    CHECK(feed(r, &t, kClean, 200) == NOW_RUNGS - 1);
  }
  // Down at once on loss over 1 % and on a retry share over the threshold;
  // a window at exactly 1 % loss is not bad; never below the lowest rung.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 2);
    feed(r, &t, kClean, 1);  // the window after the up-step
    CHECK(r.rung() == 2);
    CHECK(feed(r, &t, AutoWindow{true, 99, 1, 0}, 1) == 2);  // 1 %: not over
    CHECK(feed(r, &t, kLossy, 1) == 1);
    CHECK(feed(r, &t, kClean, 1) == 1 && feed(r, &t, kRetried, 1) == 0);
    CHECK(feed(r, &t, kLossy, 5) == 0);
  }
  // The retry band: over 8 % is bad; over 6 % up to 8 % holds the rung and
  // starts the clean run again; 6 % is clean.
  {
    AutoRule r;
    uint64_t t = 1000;
    const AutoWindow k6{true, 100, 0, 6}, k7{true, 100, 0, 7}, k8{true, 100, 0, 8}, k9{true, 100, 0, 9};
    CHECK(until_step(r, &t, k6, 100) == kUp && r.rung() == 1);  // 6 %: clean
    feed(r, &t, kClean, 1);
    CHECK(feed(r, &t, k8, 1) == 1 && feed(r, &t, k7, 50) == 1);  // 8 %: not over; the band never climbs
    CHECK(feed(r, &t, kClean, kUp - 1) == 1 && feed(r, &t, k7, 1) == 1);  // a band window just short of the hold-off
    CHECK(feed(r, &t, kClean, kUp - 1) == 1 && feed(r, &t, kClean, 1) == 2);  // the clean run started again
    feed(r, &t, kClean, 1);
    CHECK(feed(r, &t, k9, 1) == 1);  // over 8 %: down
  }
  // One bad burst drops one rung: the window after a step still holds frames
  // sent at the old rate, and is not judged. A lasting fault takes a rung
  // every second window.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 4);
    feed(r, &t, kClean, 1);
    CHECK(feed(r, &t, kLossy, 1) == 3 && feed(r, &t, kLossy, 1) == 3 && feed(r, &t, kClean, 3) == 3);
    CHECK(feed(r, &t, kLossy, 1) == 2 && feed(r, &t, kLossy, 1) == 2 && feed(r, &t, kLossy, 1) == 1);
    // Windows of any length: the next starts where the last ended (the
    // first, kWindowMs before its end).
    AutoRule s;
    const uint64_t u = 1000;
    s.on_window(kClean, u);
    CHECK(s.on_window(kClean, u - W + AutoRule::kUpCleanMs - 1) == 0 && s.on_window(kClean, u - W + AutoRule::kUpCleanMs) == 1);
  }
  // An empty window (nothing sent) is neither clean nor bad.
  {
    AutoRule r;
    uint64_t t = 1000;
    feed(r, &t, kClean, kUp - 1);
    CHECK(feed(r, &t, AutoWindow{true, 0, 0, 0}, 50) == 0);
    CHECK(feed(r, &t, kClean, 1) == 1);  // the clean run held across them
  }
  // An up-step that fails within the probation doubles the hold-off, up to
  // its cap; one that holds puts it back.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 1);
    CHECK(r.holdoff_ms() == AutoRule::kUpCleanMs);
    uint64_t hold = AutoRule::kUpCleanMs;
    for (int k = 0; k < 6; k++) {  // fails 1 s after each up-step
      CHECK(feed(r, &t, kClean, 4) == 1 && feed(r, &t, kLossy, 1) == 0);
      hold = std::min(hold * 2, AutoRule::kHoldoffMaxMs);
      CHECK(r.holdoff_ms() == hold);
      CHECK(until_step(r, &t, kClean, 1000) == int(hold / W) + 1 && r.rung() == 1);
    }
    CHECK(r.holdoff_ms() == AutoRule::kHoldoffMaxMs);
    // The last up held: the hold-off is back, and its clean run since the step covers it.
    CHECK(feed(r, &t, kClean, int(AutoRule::kUpProbeMs / W) + 1) == 2 && r.holdoff_ms() == AutoRule::kUpCleanMs);
  }
  // A failure after the probation is an ordinary down: no doubling.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 1);
    CHECK(feed(r, &t, kClean, int(AutoRule::kUpProbeMs / W)) == 1);  // the probation ends; the next up is a window off
    CHECK(feed(r, &t, kLossy, 1) == 0 && r.holdoff_ms() == AutoRule::kUpCleanMs);
  }
  // Link down: the lowest rung at once, and the climb starts again after it.
  // An up-step on probation is gone with it: a bad window after the link is
  // back does not double the hold-off.
  {
    AutoRule r;
    uint64_t t = 1000;
    climb(r, &t, 3);
    CHECK(feed(r, &t, kDown, 1) == 0 && feed(r, &t, kDown, 20) == 0);
    CHECK(feed(r, &t, kClean, 1) == 0 && feed(r, &t, kLossy, 1) == 0 && r.holdoff_ms() == AutoRule::kUpCleanMs);
    CHECK(until_step(r, &t, kClean, 100) == kUp && r.rung() == 1);
  }
  return check_done("auto_rule");
}
