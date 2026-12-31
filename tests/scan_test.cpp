// SPDX-License-Identifier: GPL-2.0-only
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
    Scan s;
    CHECK(!s.running() && !s.next(0));
    uint64_t t = 1000;
    Scan::Tune tu = s.start(t, 100);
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
    Scan s;
    s.start(0, 100);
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
    Scan s;
    s.start(0, 100);
    s.tuned(false, 100, 50);
    CHECK(s.refused().size() == 1 && s.refused()[0] == 36);
    const auto n = s.next(100);  // due at once
    CHECK(n && n->ch == 40);
  }

  // One row per camera, on its strongest channel; the others are `also`.
  {
    Scan s;
    s.start(0, 100);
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

  // Both widths: all channels at 20 MHz, then all at 10, then home at its own
  // width. A camera is listed with the width it was heard at, the first pass's
  // are kept, occupancy is the first pass's, and a channel refused twice is named once.
  {
    Scan s;
    Scan::Tune tu = s.start(0, 100, true, true);
    CHECK(s.dwells() == 2 * kNumChannels && !tu.narrow);
    size_t dwells = 0, narrow = 0;
    uint64_t t = 0;
    for (; s.running() && dwells < 200; dwells++) {
      CHECK(tu.narrow == s.narrow() && tu.ch == s.channel() && s.index() == dwells);
      narrow += tu.narrow;
      s.tuned(tu.ch != 36, t, 1);
      if (tu.ch == 40 && !tu.narrow) s.take(t + Scan::kSettleUs, cam.data(), cam.size(), -40);
      if (tu.ch == 44 && tu.narrow) s.take(t + Scan::kSettleUs, other.data(), other.size(), -50);
      t += Scan::kDwellUs;
      s.occupancy(1, -60, std::nullopt, 0);
      tu = *s.next(t);
    }
    CHECK(dwells == 2 * kNumChannels && narrow == kNumChannels && tu.full && tu.narrow && tu.ch == 100);
    const auto r = s.rows();
    CHECK(r.size() == 2 && r[0].best.ch == 40 && !r[0].best.narrow && r[1].best.ch == 44 && r[1].best.narrow);
    CHECK(s.occ().size() == kNumChannels - 1 && s.refused().size() == 1);
  }

  // Occupancy: one entry per tuned dwell, handed in once it is over and
  // before next(); a refused channel gets none, and a new scan starts empty.
  {
    Scan s;
    s.start(0, 100);
    s.tuned(true, 1000, 10);  // 36
    CHECK(!s.dwell_over(1000 + Scan::kDwellUs - 1));
    CHECK(s.dwell_over(1000 + Scan::kDwellUs));
    s.occupancy(12, -61, uint8_t(23), 140000);
    s.occupancy(99, -10, uint8_t(99), 140000);  // a second one for the same dwell: ignored
    CHECK(!s.dwell_over(1000 + Scan::kDwellUs));
    CHECK(s.next(1000 + Scan::kDwellUs)->ch == 40);
    s.tuned(false, 200000, 10);  // 40 refused
    CHECK(!s.dwell_over(200000));
    s.occupancy(5, -70, std::nullopt, 0);
    CHECK(s.next(200000)->ch == 44);
    s.tuned(true, 200000, 10);  // 44: no busy reading
    s.occupancy(0, -128, std::nullopt, 0);
    CHECK(s.occ().size() == 2);
    CHECK(s.occ()[0].ch == 36 && s.occ()[0].frames == 12 && s.occ()[0].rssi_max == -61 && s.occ()[0].busy == 23 &&
          s.occ()[0].busy_us == 140000);
    CHECK(s.occ()[1].ch == 44 && s.occ()[1].frames == 0 && !s.occ()[1].busy);
    CHECK(s.seq() == 1);
    s.start(500000, 100);
    CHECK(s.occ().empty() && s.seq() == 2);
  }
  return check_done("scan");
}
