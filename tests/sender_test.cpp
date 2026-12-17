// SPDX-License-Identifier: GPL-2.0-or-later
// docs/WIRE.md §8 sender rules and ARCHITECTURE §5.5 link up/down. The
// receipt is a beacon: it raises and drops the link and gives statistics;
// nothing here gates DATA (D20).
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
  // The early link-down: kQuietMs with neither a receipt nor an ACKed TX
  // report, and kQuietReports sampled frames the chip gave up on since.
  {
    const uint64_t q = Sender::kQuietMs;
    auto up_at = [](Sender& s, uint64_t t) {
      s.on_receipt(rcpt(0, 0), t);
      CHECK(s.link_up(t));
    };
    {  // both conditions met: down at kQuietMs, not a millisecond before
      Sender s(kEpoch);
      up_at(s, 1000);
      s.on_tx_reports(0, Sender::kQuietReports, 1100);
      CHECK(s.link_up(1000 + q - 1));
      CHECK(!s.link_up(1000 + q));
      // Up again only on fresh news, as after any down (§5.5).
      s.on_receipt(rcpt(0, 0, 0, 5), 2000);
      CHECK(!s.link_up(2000));
      s.on_receipt(rcpt(0, 0, 0, 1), 2025);
      CHECK(s.link_up(2025));
      CHECK(s.link_up(2025 + q));  // the receipt cleared the run
    }
    {  // too few failed reports: the 1 s rule alone
      Sender s(kEpoch);
      up_at(s, 1000);
      s.on_tx_reports(0, Sender::kQuietReports - 1, 1100);
      CHECK(s.link_up(1000 + Sender::kUpWindowMs));
      CHECK(!s.link_up(1000 + Sender::kUpWindowMs + 1));
    }
    {  // an ACKed report restarts both the time and the run
      Sender s(kEpoch);
      up_at(s, 1000);
      s.on_tx_reports(0, Sender::kQuietReports, 1100);
      s.on_tx_reports(1, 3, 1200);  // one ACK among failures: the return path lives
      CHECK(s.link_up(1000 + q));
      s.on_tx_reports(0, Sender::kQuietReports - 1, 1300);
      CHECK(s.link_up(1200 + q));  // a run of 3 since the ACK
      s.on_tx_reports(0, 1, 1400);
      CHECK(s.link_up(1200 + q - 1));
      CHECK(!s.link_up(1200 + q));
    }
    {  // receipts keep coming while every frame fails (the peer hears, ACKs lost): up
      Sender s(kEpoch);
      up_at(s, 1000);
      for (uint64_t t = 1025; t <= 3000; t += 25) {
        s.on_tx_reports(0, 2, t);
        if (t % 200 == 0) s.on_receipt(rcpt(0, 0), t);  // one receipt in eight gets through
        CHECK(s.link_up(t));
      }
    }
    {  // a receipt clears the run, not only the time: failures before it never count after it
      Sender s(kEpoch);
      up_at(s, 1000);
      s.on_tx_reports(0, 100, 1100);
      s.on_receipt(rcpt(0, 0), 1200);
      s.on_tx_reports(0, Sender::kQuietReports - 1, 1210);  // stale reports of frames sent before it
      CHECK(s.link_up(1200 + q));
      CHECK(s.link_up(1200 + Sender::kUpWindowMs));  // the 1 s rule alone
      CHECK(!s.link_up(1200 + Sender::kUpWindowMs + 1));
    }
    {  // an ACK and failures in one call: their order is lost, so the ACK wins and the failures are dropped
      Sender s(kEpoch);
      up_at(s, 1000);
      s.on_tx_reports(1, 100, 1100);
      CHECK(s.link_up(1100 + q));
      s.on_tx_reports(0, Sender::kQuietReports, 1100 + q);
      CHECK(!s.link_up(1100 + q));  // quiet since the ACK at 1100, and a run since
    }
    {  // the failures came, then silence from the chip too (venc paused): down once kQuietMs has passed
      Sender s(kEpoch);
      up_at(s, 1000);
      s.on_tx_reports(0, Sender::kQuietReports, 1010);
      for (uint64_t t = 1025; t < 1000 + q; t += 25) {
        s.on_tx_reports(0, 0, t);
        CHECK(s.link_up(t));
      }
      CHECK(!s.link_up(1000 + q));
    }
    {  // no reports at all (a ground, or --tx-report 0): nothing changes
      Sender s(kEpoch);
      up_at(s, 1000);
      CHECK(s.link_up(1000 + Sender::kUpWindowMs));
    }
  }
  // Link up, baseline, a clean interval, a lossy one.
  {
    Sender s(kEpoch);
    CHECK(!s.link_up(0));
    // No epoch of ours held means not heard: heard_ago 255 (WIRE §5).
    auto j = s.on_receipt(rcpt(0, 0, 0, 255, 0), 100);
    CHECK(!j.judged && !s.link_up(100));
    j = s.on_receipt(rcpt(0, 0, 0, 0), 200);  // heard our receipts, no DATA yet: up edge, baseline
    CHECK(!j.judged && s.link_up(200));
    send(s, 10);
    j = s.on_receipt(rcpt(10, 10), 300);
    CHECK(j.judged && j.delivered == 10 && j.lost == 0);
    send(s, 10);
    j = s.on_receipt(rcpt(20, 20, 2), 400);
    CHECK(j.judged && j.delivered == 10 && j.lost == 0 && j.retried == 2);
    // Frames the chip expired never arrive; a later one moves `highest` past
    // them, so they show as lost.
    send(s, 10);
    j = s.on_receipt(rcpt(30, 27, 2), 500);
    CHECK(j.judged && j.delivered == 7 && j.lost == 3);
  }

  // A lost receipt costs nothing: the next one carries the whole difference.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    s.on_receipt(rcpt(0, 0), 50);
    send(s, 20);
    // the receipt at 150 is lost
    auto j = s.on_receipt(rcpt(20, 19, 1), 250);
    CHECK(j.judged && j.delivered == 19 && j.lost == 1 && j.retried == 1);
  }

  // Link down on silence, and down when the peer stops hearing us; up again
  // only on fresh news, with a fresh baseline.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    s.on_receipt(rcpt(0, 0), 100);
    CHECK(s.link_up(1100) && !s.link_up(1101));
    send(s, 5);
    auto j = s.on_receipt(rcpt(5, 5), 1200);  // back up: baseline, not judged
    CHECK(s.link_up(1200) && !j.judged);
    s.on_receipt(rcpt(5, 5, 0, 40), 1300);  // 40 intervals (1 s): still heard
    CHECK(s.link_up(1300));
    s.on_receipt(rcpt(5, 5, 0, 41), 1325);  // 41: the peer no longer hears us
    CHECK(!s.link_up(1325));
    // A stale receipt (heard 2 intervals ago) does not raise the link; one
    // heard within the last interval does.
    s.on_receipt(rcpt(5, 5, 0, 2), 1350);
    CHECK(!s.link_up(1350));
    s.on_receipt(rcpt(5, 5, 0, 1), 1375);
    CHECK(s.link_up(1375));
    s.on_receipt(rcpt(5, 5, 0, 30), 1400);  // once up, it stays up to 40
    CHECK(s.link_up(1400));
  }

  // Receipt loss as measured (up to 8 %) never drops the link: it takes a
  // second with no receipt at all.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    CHECK(s.link_up(975) && s.link_up(1000) && !s.link_up(1001));
  }

  // Peer restart: its counters for our epoch restart at 0.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    send(s, 50);
    s.on_receipt(rcpt(50, 50), 100);
    s.on_peer_restart();
    send(s, 4);
    auto j = s.on_receipt(rcpt(54, 4), 200);  // first receipt after the restart: baseline
    CHECK(!j.judged);
    send(s, 4);
    j = s.on_receipt(rcpt(58, 8), 400);
    CHECK(j.judged && j.delivered == 4 && j.lost == 0);
  }

  // A peer restart mid-stream: the new receiver's first receipt says it heard
  // nothing (highest 0), the next starts at the first frame it heard. The
  // frames before the restart are not booked as lost (bench 2026-11-20: 3475).
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    send(s, 100);
    s.on_receipt(rcpt(100, 100), 25);
    s.on_peer_restart();
    s.on_receipt(rcpt(0, 0), 50);  // baseline: heard none of ours yet
    send(s, 10);
    auto j = s.on_receipt(rcpt(110, 10), 75);
    CHECK(j.judged && j.delivered == 10 && j.lost == 0);
  }
  // The same across a link-down and up: frames handed over into the outage
  // are not booked as lost.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    send(s, 100);
    s.on_receipt(rcpt(100, 100), 25);
    CHECK(!s.link_up(2000));
    send(s, 50);  // handed over into the outage
    s.on_receipt(rcpt(100, 100), 2025);  // up again, heard none of them: baseline
    send(s, 10);
    auto j = s.on_receipt(rcpt(160, 109), 2050);
    CHECK(j.judged && j.delivered == 9 && j.lost == 1);
  }

  // A receipt whose counters cannot be true is not used; the next one
  // sets a new baseline (bench 2026-11-20: such receipts wrapped delivered,
  // lost and retried by 2^32).
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    send(s, 20);
    s.on_receipt(rcpt(20, 18, 4), 25);
    send(s, 10);
    CHECK(s.on_receipt(rcpt(30, 28, 3), 50).rejected);  // retried went down
    s.on_receipt(rcpt(30, 28, 4), 55);                  // a new baseline
    CHECK(s.on_receipt(rcpt(30, 2, 0), 75).rejected);   // like a fresh receiver, same epoch
    s.on_receipt(rcpt(30, 28, 4), 80);
    CHECK(s.on_receipt(rcpt(19, 18, 4), 100).rejected);  // highest went down
    s.on_receipt(rcpt(30, 28, 4), 105);
    send(s, 10);
    auto j = s.on_receipt(rcpt(40, 38, 5), 125);
    CHECK(j.judged && j.delivered == 10 && j.lost == 0 && j.retried == 1);
  }
  // Impossible on its own, baseline or not: a frame not yet sent, more
  // unique than highest, more retried than unique.
  {
    Sender s(kEpoch);
    send(s, 10);
    CHECK(s.on_receipt(rcpt(11, 5), 0).rejected);
    CHECK(s.on_receipt(rcpt(5, 6), 0).rejected);
    CHECK(s.on_receipt(rcpt(5, 5, 6), 0).rejected);
    CHECK(!s.on_receipt(rcpt(10, 10, 10), 0).rejected);
  }
  // Statistics never cost the link: a peer whose `highest` stays ahead of
  // our counter (one misread frame number at its end) has every receipt
  // rejected, and the link stays up on them (review 2026-11-20: rejecting
  // them whole took the link down for good, the counter never caught up).
  {
    Sender s(kEpoch);
    CHECK(s.on_receipt(rcpt(70000, 1), 0).rejected && s.link_up(0));
    for (uint64_t t = 25; t <= 5000; t += 25) CHECK(s.on_receipt(rcpt(70000, 1), t).rejected);
    CHECK(s.link_up(5000));
  }
  // A wrong receipt that looked plausible became the baseline: the genuine
  // ones after it read as lower. One is rejected, the next sets a new
  // baseline, and the link never notices.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    send(s, 100);
    s.on_receipt(rcpt(100, 100, 50), 25);  // wrong: retried far too high
    send(s, 10);
    CHECK(s.on_receipt(rcpt(110, 110, 3), 50).rejected);
    auto j = s.on_receipt(rcpt(110, 110, 3), 75);
    CHECK(!j.rejected && !j.judged);
    send(s, 10);
    j = s.on_receipt(rcpt(120, 120, 4), 100);
    CHECK(j.judged && j.delivered == 10 && j.retried == 1);
    CHECK(s.link_up(1050));
  }
  // Lower counters after a peer restart are the new receiver's, not rejected.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    send(s, 50);
    s.on_receipt(rcpt(50, 50, 5), 25);
    s.on_peer_restart();
    send(s, 5);
    auto j = s.on_receipt(rcpt(55, 5), 50);
    CHECK(!j.rejected && !j.judged);
  }
  // A receipt about another epoch is never checked or judged.
  {
    Sender s(kEpoch);
    CHECK(!s.on_receipt(rcpt(999, 999, 0, 0, 0x1234), 0).rejected);
  }

  // Not about our epoch (the peer has not heard us yet): never judged.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    auto j = s.on_receipt(rcpt(9, 9, 0, 0, 0x1234), 25);
    CHECK(!j.judged);
  }

  // Two threads stamp times: a `now` older than the last receipt is age 0,
  // not a wrap that reads as down.
  {
    Sender s(kEpoch);
    s.on_receipt(rcpt(0, 0), 0);
    s.on_receipt(rcpt(0, 0), 200);
    CHECK(s.link_up(199));
  }

  // The counter: 1, 2, ...
  {
    Sender s(kEpoch);
    CHECK(s.take_counter() == 1 && s.take_counter() == 2 && s.counter() == 2);
  }
  return check_done("sender");
}
