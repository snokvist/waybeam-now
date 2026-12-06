// SPDX-License-Identifier: GPL-2.0-or-later
// The auto mode's rule (D46), without the radio: down on loss and on retry
// share, up after the hold-off, the doubling hold-off and its cap, the lowest
// rung while down, never past either end, one rung per bad burst.
#include "check.h"
#include "../src/auto_rule.h"

using namespace now;

namespace {
constexpr uint64_t W = AutoRule::kWindowMs;
const AutoWindow kClean{true, 100, 0, 1}, kLossy{true, 98, 2, 0}, kRetried{true, 100, 0, 11}, kDown{false, 0, 0, 0};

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
}  // namespace

int main() {
  constexpr int kUp = int(AutoRule::kUpCleanMs / W);  // windows to an up-step: 20

  // Up one rung per hold-off of clean windows, from the lowest; never past the top.
  {
    AutoRule r;
    uint64_t t = 1000;
    CHECK(r.rung() == 0);
    for (int g = 1; g < NOW_RUNGS; g++) CHECK(until_step(r, &t, kClean, 100) == kUp && r.rung() == g);
    CHECK(feed(r, &t, kClean, 200) == NOW_RUNGS - 1);
  }
  // Down at once on loss over 1 % and on a retry share over the threshold;
  // a window at exactly 1 % loss is not bad; never below the lowest rung.
  {
    AutoRule r;
    uint64_t t = 1000;
    feed(r, &t, kClean, 2 * kUp);
    CHECK(r.rung() == 2);
    CHECK(feed(r, &t, AutoWindow{true, 99, 1, 0}, 1) == 2);  // 1 %: not over
    CHECK(feed(r, &t, kLossy, 1) == 1);
    CHECK(feed(r, &t, kRetried, 1) == 0);
    CHECK(feed(r, &t, kLossy, 5) == 0);
  }
  // One bad window at the top drops one rung: the window that straddles the
  // step is not judged, so a burst moves one rung, a lasting fault one per window after it.
  {
    AutoRule r;
    uint64_t t = 1000;
    feed(r, &t, kClean, 4 * kUp);
    CHECK(r.rung() == 4);
    CHECK(feed(r, &t, kLossy, 1) == 3 && feed(r, &t, kClean, 3) == 3);
    AutoRule s;
    uint64_t u = 1000;
    feed(s, &u, kClean, 4 * kUp);
    r.on_window(kLossy, u += W);
    CHECK(s.on_window(kLossy, u += W) == 3);
    // Windows ending off the grid: one that began before the step is not judged.
    CHECK(s.on_window(kLossy, u + W / 2) == 3 && s.on_window(kLossy, u + W / 2 + W) == 2);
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
    feed(r, &t, kClean, kUp);
    CHECK(r.rung() == 1 && r.holdoff_ms() == AutoRule::kUpCleanMs);
    uint64_t hold = AutoRule::kUpCleanMs;
    for (int k = 0; k < 6; k++) {  // fails 1 s after each up-step
      CHECK(feed(r, &t, kClean, 4) == 1 && feed(r, &t, kLossy, 1) == 0);
      hold = std::min(hold * 2, AutoRule::kHoldoffMaxMs);
      CHECK(r.holdoff_ms() == hold);
      CHECK(until_step(r, &t, kClean, 1000) == int(hold / W) && r.rung() == 1);
    }
    CHECK(r.holdoff_ms() == AutoRule::kHoldoffMaxMs);
    // The last up held: the hold-off is back, and its clean run since the step already covers it.
    CHECK(feed(r, &t, kClean, int(AutoRule::kUpProbeMs / W)) == 2 && r.holdoff_ms() == AutoRule::kUpCleanMs);
    // A failure after the probation is an ordinary down: no doubling.
    feed(r, &t, kClean, int(AutoRule::kUpProbeMs / W) - 1);
    CHECK(r.rung() == 2 && feed(r, &t, kLossy, 1) == 1 && r.holdoff_ms() == AutoRule::kUpCleanMs);
  }
  // Link down: the lowest rung at once, and the climb starts again after it.
  {
    AutoRule r;
    uint64_t t = 1000;
    feed(r, &t, kClean, 3 * kUp);
    CHECK(r.rung() == 3 && feed(r, &t, kDown, 1) == 0 && feed(r, &t, kDown, 20) == 0);
    CHECK(until_step(r, &t, kClean, 100) == kUp && r.rung() == 1);
  }
  return check_done("auto_rule");
}
