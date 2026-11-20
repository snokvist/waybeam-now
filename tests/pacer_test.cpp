// SPDX-License-Identifier: GPL-2.0-or-later
// ARCHITECTURE §3 per-packet times (1400 B + 36 B headers) and the §5.2 pacer.
#include <cmath>

#include "check.h"
#include "now/pacer.h"

using namespace now;

static bool near(double got, double want_ms) { return std::fabs(got / 1000.0 - want_ms) <= 0.05 * want_ms; }

int main() {
  CHECK(kFixedOverheadUs == 197.5);
  CHECK(near(airtime_us(1436, 0), 1.97));
  CHECK(near(airtime_us(1436, 1), 1.08));
  CHECK(near(airtime_us(1436, 2), 0.79));
  CHECK(near(airtime_us(1436, 3), 0.64));
  CHECK(near(airtime_us(1436, 4), 0.49));
  CHECK(near(airtime_us(1436, 5), 0.42));
  CHECK(near(airtime_us(1436, 7), 0.37));
  // "Air used at 8 Mbit/s": 8e6 / (1400*8) packets/s x per-packet time.
  const double pps = 8e6 / (1400 * 8);
  CHECK(std::fabs(pps * airtime_us(1436, 2) / 1e6 - 0.56) < 0.01);
  CHECK(std::fabs(pps * airtime_us(1436, 4) / 1e6 - 0.35) < 0.01);

  // Burst of two, then one per modelled airtime.
  Pacer p;
  const double a = airtime_us(1436, 4);  // ~494 µs
  CHECK(p.ready(1000));
  p.sent(1000, a);
  CHECK(p.ready(1000));
  p.sent(1000, a);
  CHECK(!p.ready(1000));
  CHECK(!p.ready(1493));
  CHECK(p.ready(1494) && p.next_us() == 1494);
  p.sent(1494, a);
  CHECK(!p.ready(1494));
  // Idle air resets: after a long gap, a burst of two again.
  CHECK(p.ready(100000));
  p.sent(100000, a);
  CHECK(p.ready(100000));
  return check_done("pacer");
}
