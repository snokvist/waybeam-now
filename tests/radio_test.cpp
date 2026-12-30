// SPDX-License-Identifier: GPL-2.0-only
// SendFails (include/now/radio.h): a radio whose every send fails, told from
// one that fails now and then or is not used.
#include "check.h"
#include "now/radio.h"

using namespace now;

int main() {
  constexpr uint64_t s = 1000000;
  {  // a ground's receipts, 40 a second, all refused
    SendFails f;
    f.on_send(true, 10 * s);
    CHECK(!f.dead(100 * s));  // nothing sent: nothing failed
    uint64_t t = 100 * s;
    for (; t < 100 * s + SendFails::kForUs; t += 25000) {
      f.on_send(false, t);
      CHECK(!f.dead(t));
    }
    f.on_send(false, t);
    CHECK(f.dead(t) && f.dead(t - 10));  // the main loop's clock may be read before the last failure
    f.on_send(true, t);  // one goes through: all forgotten
    CHECK(!f.dead(t));
  }
  {  // a second of failures, then a scan, which sends nothing; then failures again
    SendFails f;
    uint64_t t = s;
    for (; t < 2 * s; t += 20000) f.on_send(false, t);
    for (; t < 9 * s; t += 20000) CHECK(!f.dead(t));
    for (; t < 13 * s; t += 20000) {
      f.on_send(false, t);
      CHECK(!f.dead(t));
    }
  }
  {  // one in a hundred goes through: a bad radio, not a dead one
    SendFails f;
    for (int i = 0; i < 2000; i++) {
      f.on_send(i % 100 == 0, uint64_t(i) * 25000);
      CHECK(!f.dead(uint64_t(i) * 25000));
    }
  }
  {  // a few failures, then nothing to send
    SendFails f;
    for (uint32_t i = 0; i + 1 < SendFails::kMin; i++) f.on_send(false, s + i);
    CHECK(!f.dead(1000 * s));
  }
  return check_done("radio");
}
