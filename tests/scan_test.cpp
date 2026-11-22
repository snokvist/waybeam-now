// SPDX-License-Identifier: GPL-2.0-or-later
// The ground's scan without the radio (D31): the dwell schedule, the settle
// window, refused channels, and one row per camera.
#include <vector>

#include "check.h"
#include "now/link.h"
#include "../src/scan.h"

using namespace now;

// A camera's receipt on link `id`, from the real producer.
static std::vector<uint8_t> receipt(uint16_t id) {
  LinkConfig c;
  c.link_id = id;
  c.role = 0;
  return Link(c).receipt_frame();
}

int main() {
  const auto cam = receipt(0x6130), other = receipt(0x1234);
  const auto ground = [] {
    LinkConfig c;
    c.link_id = 0x6130;
    c.role = 1;
    return Link(c).receipt_frame();
  }();

  // The schedule: 25 dwells of kDwellUs, then home with a full set; nothing
  // is due before a dwell ends.
  {
    Scan s(100);
    CHECK(!s.running() && !s.next(0));
    uint64_t t = 1000;
    Scan::Tune tu = s.start(t);
    CHECK(s.running() && tu.ch == 36 && !tu.full);
    std::vector<uint8_t> chans{tu.ch};
    for (int guard = 0; guard < 100; guard++) {
      t += 500;
      s.tuned(true, t, 500);
      CHECK(!s.next(t + Scan::kDwellUs - 1));
      CHECK(s.wait_us(t, 20000) == 20000 && s.wait_us(t + Scan::kDwellUs - 5000, 20000) == 5000);
      t += Scan::kDwellUs;
      const auto n = s.next(t);
      CHECK(n.has_value());
      if (!n) break;
      tu = *n;
      if (tu.full) break;
      chans.push_back(tu.ch);
    }
    CHECK(tu.full && tu.ch == 100 && !s.running() && chans.size() == kNumChannels);
    CHECK(chans.front() == 36 && chans.back() == 165 && s.retune_max_us() == 500 && s.refused().empty());
    CHECK(s.wait_us(t, 20000) == 20000);  // not running: the caller's own wait
  }

  // Settle: frames stamped within kSettleUs of a tune are the scan's (dropped),
  // also after the way home; then frames go to the Link again.
  {
    Scan s(100);
    s.start(0);
    s.tuned(true, 1000, 1000);
    CHECK(s.take(1000 + Scan::kSettleUs - 1, cam.data(), cam.size(), -30) && s.heard().empty());
    CHECK(s.take(1000 + Scan::kSettleUs, cam.data(), cam.size(), -30) && s.heard().size() == 1);
    CHECK(s.take(1000 + Scan::kSettleUs, ground.data(), ground.size(), -30) && s.heard().size() == 1);  // a ground's: not listed
    while (s.running()) {
      const auto n = s.next(UINT64_MAX / 2);
      if (n) s.tuned(true, 5000000, 1000);
    }
    CHECK(s.take(5000000 + Scan::kSettleUs - 1, cam.data(), cam.size(), -30));   // stale: dropped
    CHECK(!s.take(5000000 + Scan::kSettleUs, cam.data(), cam.size(), -30));      // the Link's again
  }

  // A refused channel is listed and skipped at once; its frames are not credited.
  {
    Scan s(100);
    s.start(0);
    s.tuned(false, 100, 50);
    CHECK(s.refused().size() == 1 && s.refused()[0] == 36);
    const auto n = s.next(100);  // due at once
    CHECK(n && n->ch == 40);
  }

  // One row per camera, on its strongest channel; the others are `also`.
  {
    Scan s(100);
    s.start(0);
    auto dwell_on = [&](uint8_t ch) {
      while (s.channel() != ch) {
        s.tuned(true, 0, 1);
        s.next(Scan::kDwellUs);
      }
      s.tuned(true, 0, 1);
    };
    dwell_on(100);
    for (int i = 0; i < 5; i++) s.take(Scan::kSettleUs, cam.data(), cam.size(), -29);
    s.take(Scan::kSettleUs, other.data(), other.size(), -70);
    dwell_on(112);
    for (int i = 0; i < 5; i++) s.take(Scan::kSettleUs, cam.data(), cam.size(), -61);
    dwell_on(124);
    s.take(Scan::kSettleUs, cam.data(), cam.size(), -78);
    const auto r = s.rows();
    CHECK(r.size() == 2 && s.heard().size() == 4);
    if (r.size() == 2) {
      CHECK(r[0].best.ch == 100 && r[0].best.h.link_id == 0x1234 && r[0].also.empty());
      CHECK(r[1].best.ch == 100 && r[1].best.h.link_id == 0x6130 && r[1].best.rssi() == -29 && r[1].best.n == 5);
      CHECK(r[1].also == std::vector<uint8_t>({112, 124}));
    }
  }
  return check_done("scan");
}
