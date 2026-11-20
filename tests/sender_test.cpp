// SPDX-License-Identifier: GPL-2.0-or-later
// docs/WIRE.md §8 sender arithmetic and ARCHITECTURE §5.5 link up/down.
#include "check.h"
#include "now/sender.h"

using namespace now;

static const uint32_t kEpoch = 0xA1B2C3D4;

static Receipt rcpt(uint32_t highest, uint32_t unique, uint32_t retried = 0, uint8_t heard_ago = 0,
                    uint32_t epoch = kEpoch) {
  Receipt r;
  r.peer_epoch = epoch;
  r.highest = highest;
  r.unique = unique;
  r.retried = retried;
  r.heard_ago = heard_ago;
  return r;
}

static void send(Sender& s, int n) {
  for (int i = 0; i < n; i++) s.take_counter();
}

int main() {
  // Link up, baseline, a clean interval, a lossy one.
  {
    Sender s(kEpoch);
    CHECK(!s.link_up(0) && !s.data_allowed(0));
    // No epoch of ours held means not heard: heard_ago 255 (WIRE §5).
    auto j = s.on_receipt(rcpt(0, 0, 0, 255, 0), 100);
    CHECK(!j.judged && !s.link_up(100));
    j = s.on_receipt(rcpt(0, 0, 0, 0), 200);      // heard our receipts, no DATA yet: up edge, baseline
    CHECK(!j.judged && s.link_up(200) && s.data_allowed(200));
    send(s, 10);                                  // 1..10
    j = s.on_receipt(rcpt(10, 10), 300);
    CHECK(j.judged && j.delivered == 10 && j.lost == 0 && j.in_flight == 0);
    send(s, 10);                                  // 11..20
    j = s.on_receipt(rcpt(20, 20, 2), 400);
    CHECK(j.judged && j.delivered == 10 && j.lost == 0 && j.retried == 2 && j.in_flight == 0);
    send(s, 10);                                  // 21..30, 23 and 27 lost
    j = s.on_receipt(rcpt(30, 28, 2), 500);
    CHECK(j.judged && j.delivered == 8 && j.lost == 2 && j.tail_lost == 0);
  }

  // Tail loss: frames above `highest`, handed over before the receipt four
  // back arrived (100 ms), count lost once — and not again when `highest`
  // passes them. Younger ones may only be queued behind a long chain.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    send(s, 10);
    s.on_receipt(rcpt(10, 10), 25);              // own counter 10 here
    send(s, 10);                                  // 11..20; only 11..15 arrive
    auto j = s.on_receipt(rcpt(15, 15), 50);      // counter 20 here
    CHECK(j.judged && j.delivered == 5 && j.lost == 0 && j.tail_lost == 0 && j.in_flight == 5);
    j = s.on_receipt(rcpt(15, 15), 75);
    CHECK(j.tail_lost == 0);
    j = s.on_receipt(rcpt(15, 15), 100);
    CHECK(j.tail_lost == 0);
    j = s.on_receipt(rcpt(15, 15), 125);          // 16..20 handed before the receipt at 50: 75 ms, still young
    CHECK(j.tail_lost == 0);
    j = s.on_receipt(rcpt(15, 15), 150);          // four receipts on: 100 ms old, lost
    CHECK(j.judged && j.delivered == 0 && j.tail_lost == 5 && j.lost == 5);
    send(s, 5);                                   // 21..25 all arrive
    j = s.on_receipt(rcpt(25, 20), 175);
    CHECK(j.judged && j.delivered == 5 && j.lost == 0);  // 16..20 not counted twice
  }

  // A burst delayed 60 ms behind retry chains, then delivered: no loss booked.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    send(s, 18);
    s.on_receipt(rcpt(18, 18), 25);
    send(s, 18);                                  // 19..36 stuck in the chip
    auto j = s.on_receipt(rcpt(18, 18), 50);
    CHECK(j.lost == 0);
    j = s.on_receipt(rcpt(18, 18), 75);
    CHECK(j.lost == 0);
    j = s.on_receipt(rcpt(36, 36), 100);          // all of them, late
    CHECK(j.delivered == 18 && j.lost == 0);
  }

  // A lost receipt costs nothing: the next one carries the whole difference.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    s.on_receipt(rcpt(0, 0), 50);                 // baseline at counter 0
    send(s, 20);
    // the receipt at 150 is lost
    auto j = s.on_receipt(rcpt(20, 19, 1), 250);
    CHECK(j.judged && j.delivered == 19 && j.lost == 1 && j.retried == 1);
  }

  // In-flight bound, checked before every handover: at most 32 frames above
  // max(highest, W), receipts or not. A fade stops handover at 32.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    s.on_receipt(rcpt(0, 0), 10);
    send(s, 31);
    CHECK(s.in_flight() == 31 && !s.gated() && s.data_allowed(20));
    send(s, 1);                                   // 32: no receipt since, still stops
    CHECK(s.in_flight() == 32 && s.gated() && !s.data_allowed(20));
    auto j = s.on_receipt(rcpt(1, 1, 0, 0), 35);  // one delivered: room for one more
    CHECK(j.in_flight == 31 && !j.wrote_off && !s.gated() && s.data_allowed(35));
    send(s, 1);
    CHECK(s.gated());
    // Stalled, but the peer has not heard us this interval: no write-off.
    j = s.on_receipt(rcpt(1, 1, 0, 1), 60);
    CHECK(!j.wrote_off && s.gated() && s.write_offs() == 0);
    // Stalled and the peer heard us this interval: the 32 are gone.
    j = s.on_receipt(rcpt(1, 1, 0, 0), 85);
    CHECK(j.wrote_off && s.write_offs() == 1 && s.write_off_mark() == 33 && !s.gated() && s.data_allowed(85));
    // Delivery still moving (a long chain, a deaf ACK): never written off.
    send(s, 32);                                  // 34..65
    j = s.on_receipt(rcpt(36, 4, 0, 0), 110);
    CHECK(!j.wrote_off && s.in_flight() == 29 && !s.gated());
    send(s, 3);
    j = s.on_receipt(rcpt(38, 6, 0, 0), 135);
    CHECK(!j.wrote_off && s.in_flight() == 30);
    send(s, 4);                                   // still stopped after it, but moving
    j = s.on_receipt(rcpt(39, 7, 0, 0), 160);
    CHECK(!j.wrote_off && s.gated() && s.in_flight() == 33);
    // Gate off (cell 2): in-flight is only logged.
    s.set_gate_enabled(false);
    send(s, 100);
    j = s.on_receipt(rcpt(39, 7), 185);
    CHECK(j.in_flight == 133 && !s.gated() && s.data_allowed(185));
  }

  // Link down on silence, and down when the peer stops hearing us; the
  // down->up edge sets W and a fresh baseline.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    s.on_receipt(rcpt(0, 0), 100);
    send(s, 5);
    CHECK(s.link_up(1100) && !s.link_up(1101));
    send(s, 5);                                   // 6..10 handed over while it decided
    auto j = s.on_receipt(rcpt(5, 5), 1200);      // back up
    CHECK(s.link_up(1200) && !j.judged && s.write_off_mark() == 10 && j.in_flight == 0);
    s.on_receipt(rcpt(5, 5, 0, 40), 1300);        // 40 intervals (1 s): still heard
    CHECK(s.link_up(1300));
    s.on_receipt(rcpt(5, 5, 0, 41), 1325);        // 41: the peer no longer hears us
    CHECK(!s.link_up(1325) && !s.data_allowed(1325));
    // Up again only on fresh news: a stale receipt (heard 2 intervals ago) does
    // not raise the link; one heard within the last interval does.
    s.on_receipt(rcpt(5, 5, 0, 2), 1350);
    CHECK(!s.link_up(1350));
    s.on_receipt(rcpt(5, 5, 0, 1), 1375);
    CHECK(s.link_up(1375));
    s.on_receipt(rcpt(5, 5, 0, 30), 1400);        // once up, it stays up to 40
    CHECK(s.link_up(1400));
  }

  // Peer restart: its counters for our epoch restart at 0.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    send(s, 50);
    s.on_receipt(rcpt(50, 50), 100);
    s.on_peer_restart();
    send(s, 4);                                   // 51..54, heard by the restarted peer
    auto j = s.on_receipt(rcpt(54, 4), 200);      // first receipt after the restart: baseline
    CHECK(!j.judged && j.in_flight == 0 && s.write_off_mark() == 50);
    send(s, 4);
    j = s.on_receipt(rcpt(58, 8), 400);
    CHECK(j.judged && j.delivered == 4 && j.lost == 0);
  }

  // Two threads stamp times: a `now` older than the last receipt is age 0,
  // not a wrap that reads as down (a false down/up edge would write frames off).
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    send(s, 20);
    s.on_receipt(rcpt(15, 15), 200);
    CHECK(s.link_up(199) && s.data_allowed(199) && s.write_off_mark() == 0);
    send(s, 5);
    auto j = s.on_receipt(rcpt(25, 20), 300);
    CHECK(j.judged && j.delivered == 5 && j.lost == 5);
  }

  // Rate change: the baseline is the first receipt past the change counter.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    send(s, 10);
    s.on_receipt(rcpt(10, 10), 100);
    send(s, 5);
    s.on_rate_change();                            // at counter 15
    auto j = s.on_receipt(rcpt(15, 15), 200);
    CHECK(!j.judged);
    send(s, 5);
    j = s.on_receipt(rcpt(20, 20), 300);           // passes 15: sets the baseline
    CHECK(!j.judged);
    send(s, 5);
    j = s.on_receipt(rcpt(25, 24), 400);
    CHECK(j.judged && j.delivered == 4 && j.lost == 1);
  }
  return check_done("sender");
}
