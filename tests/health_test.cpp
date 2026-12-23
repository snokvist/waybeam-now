// SPDX-License-Identifier: GPL-2.0-or-later
// The health verdict (include/now/health.h): each reason on its own, the
// healthy case, down over everything, and counters that go backwards.
#include "check.h"
#include "now/health.h"

using namespace now;

namespace {

HealthSample base() {
  HealthSample s;
  s.link_up = true;
  s.delivered = 1000;
  s.txr_n = 1000;
  s.txr_airings = 1010;
  s.rx_highest = 500;
  s.rx_unique = 500;
  s.rcpt_gap_max_ms = 26;
  s.rssi_sum = -3000;
  s.rssi_n = 100;
  return s;
}

// One healthy second on top of `a`: 500 frames, 1.02 airings, all heard.
HealthSample next(const HealthSample& a) {
  HealthSample b = a;
  b.delivered += 500;
  b.txr_n += 500;
  b.txr_airings += 510;
  b.rx_highest += 500;
  b.rx_unique += 500;
  b.rx_video += 500;
  b.video_in += 900;
  b.drains += 90;
  b.rssi_sum += -40 * 50;
  b.rssi_n += 50;
  return b;
}

}  // namespace

int main() {
  const HealthSample a = base();
  // Healthy.
  {
    const Health h = assess(a, next(a));
    CHECK(h.verdict == Health::Verdict::Good && h.reasons == 0);
    CHECK(h.airings_per_frame > 1.01 && h.airings_per_frame < 1.03);
    CHECK(reasons_json(h.reasons) == "[]");
    CHECK(h.tx_delivered == 500 && h.rx_video == 500 && h.rssi_dbm == -40.0);  // this second's RSSI, not the run's
  }
  // View only: the link is never up, so the verdict is what is heard.
  {
    HealthSample b = next(a);
    b.link_up = false, b.view_only = true;
    CHECK(assess(a, b).verdict == Health::Verdict::Good && assess(a, b).reasons == 0);
    b.rx_unique -= 20;  // 20 of 500 lost
    CHECK(assess(a, b).verdict == Health::Verdict::Degraded && assess(a, b).reasons == kHealthRxLost);
    HealthSample q = a;  // silence, whatever another ground's link says
    q.view_only = true;
    CHECK(assess(a, q).verdict == Health::Verdict::Down && assess(a, q).reasons == kHealthDown);
    q.rx_unique++, q.rx_highest++;  // the ear alone heard it
    CHECK(assess(a, q).verdict == Health::Verdict::Good);
  }
  // Each reason alone makes the link degraded.
  {
    HealthSample b = next(a);
    b.lost += 6;  // 6 of 506: over 1 %
    Health h = assess(a, b);
    CHECK(h.verdict == Health::Verdict::Degraded && h.reasons == kHealthTxLost && h.tx_lost == 6);

    b = next(a);
    b.txr_airings = a.txr_airings + 1000;  // 2.0 per frame
    h = assess(a, b);
    CHECK(h.reasons == kHealthRetries && h.airings_per_frame == 2.0);

    b = next(a);
    b.txr_retry_drops += 1;
    b.txr_expired += 2;
    h = assess(a, b);
    CHECK(h.reasons == kHealthChipDrops && h.chip_drops == 3);

    b = next(a);
    b.overflow_video += 4;
    h = assess(a, b);
    CHECK(h.reasons == kHealthHostDrops && h.host_drops == 4);

    b = next(a);  // D37: a second of video that never emptied venc's socket is a shortfall
    b.drains = a.drains;
    CHECK(assess(a, b).reasons == kHealthHostDrops);
    b.video_in = a.video_in;  // no video at all is not one
    CHECK(assess(a, b).reasons == 0);

    b = next(a);
    b.rx_unique -= 7;  // 7 of the peer's 500 counters never arrived
    h = assess(a, b);
    CHECK(h.reasons == kHealthRxLost && h.rx_lost == 7);

    b = next(a);
    b.rcpt_gap_max_ms = 140;
    h = assess(a, b);
    CHECK(h.reasons == kHealthReceiptGap);
    CHECK(reasons_json(kHealthTxLost | kHealthReceiptGap) == "[\"tx_lost\",\"receipt_gap\"]");
  }
  // Exactly at the limits is still good.
  {
    HealthSample b = next(a);
    b.txr_airings = a.txr_airings + 750;  // 1.5
    b.rcpt_gap_max_ms = kHealthReceiptGapMs;
    b.lost += 5;       // 5 of 505
    b.rx_unique -= 5;  // 5 of 500
    const Health h = assess(a, b);
    CHECK(h.verdict == Health::Verdict::Good && h.tx_lost == 5 && h.rx_lost == 5);  // counted, not a reason
  }
  // Down wins, whatever else is true.
  {
    HealthSample b = next(a);
    b.link_up = false;
    b.lost += 9;
    const Health h = assess(a, b);
    CHECK(h.verdict == Health::Verdict::Down && (h.reasons & kHealthDown) && (h.reasons & kHealthTxLost));
    CHECK(std::string(verdict_name(h.verdict)) == "down");
  }
  // No TX reports (the option off): airings unknown, not a reason.
  {
    HealthSample b = next(a);
    b.txr_n = a.txr_n;
    b.txr_airings = a.txr_airings;
    const Health h = assess(a, b);
    CHECK(h.airings_per_frame == 0 && h.verdict == Health::Verdict::Good);
  }
  // A peer restart resets the receiver's counters: no loss for that second,
  // and nothing for the first frame of a fresh receiver.
  {
    HealthSample b = next(a);
    b.rx_highest = 40;
    b.rx_unique = 12;
    CHECK(assess(a, b).rx_lost == 0);
    HealthSample fresh = a;
    fresh.rx_highest = fresh.rx_unique = 0;
    b = a;
    b.rx_highest = 9000;  // first frame heard carried counter 9000
    b.rx_unique = 1;
    CHECK(assess(fresh, b).rx_lost == 0 && assess(fresh, b).verdict == Health::Verdict::Good);
  }
  // The link report (WIRE §12): RSSI rounded, 0 only when nothing was heard.
  {
    Health h;
    h.rssi_dbm = -37.6;
    h.reasons = kHealthRetries | kHealthJump;
    now_report r = report_of(h, 44);
    CHECK(r.rssi_dbm == -38 && r.channel == 44 && r.reasons == (kHealthRetries | kHealthJump));
    h.rssi_dbm = 0;
    CHECK(report_of(h, 44).rssi_dbm == 0);
    h.rssi_dbm = -0.3;  // heard: never reads as "none heard"
    CHECK(report_of(h, 44).rssi_dbm == -1);
    h.rssi_dbm = -200;
    CHECK(report_of(h, 44).rssi_dbm == -128);
  }
  // D29: the control status, every arm.
  CHECK(std::string(control_status(false, true, true, false, 0, 9, 0)) == "no key");
  CHECK(std::string(control_status(true, false, true, false, 0, 9, 0)) == "waiting");
  CHECK(std::string(control_status(true, true, false, false, 0, 9, 0)) == "peer has no key");
  CHECK(std::string(control_status(true, true, true, false, 3, 0, 0)) == "key mismatch");
  CHECK(std::string(control_status(true, true, true, false, 3, 1, 0)) == "ok");  // a restart's few bad tags
  CHECK(std::string(control_status(true, true, true, false, 0, 0, 4)) == "ok");
  CHECK(std::string(control_status(true, true, true, false, 0, 0, 5)) == "idle");
  CHECK(std::string(control_status(true, true, true, false, 0, 0, UINT64_MAX)) == "idle");
  CHECK(std::string(control_status(true, true, true, true, 0, 0, UINT64_MAX)) == "key mismatch");  // D34: no tags fail, nothing is aired
  return check_done("health");
}
