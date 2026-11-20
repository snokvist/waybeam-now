// SPDX-License-Identifier: GPL-2.0-or-later
// docs/ARCHITECTURE.md §5.3 rate loop and docs/WIRE.md §8 trial batches.
#include <algorithm>
#include <vector>

#include "check.h"
#include "now/rate.h"

using namespace now;

static const uint32_t kEpoch = 0xA1B2C3D4;

// One sender end: video frames handed over, receipts every 25 ms. The
// Judgement is built directly, so the loop is tested apart from the Sender.
struct Sim {
  RateLoop loop;
  uint64_t t = 0;
  uint32_t seq = 0, counter = 0, trials = 0;
  uint32_t copies = 0;  // trial copies handed over since the last receipt
  int changes = 0;
  std::vector<int> got_seq;  // if set: copies arriving per batch, in turn
  size_t got_i = 0;
  explicit Sim(uint8_t home) : loop(home) { loop.tick(true, 0); }  // link up at t=0

  void video(int n) {
    for (int i = 0; i < n; i++)
      if (loop.on_video(++counter, t)) copies++;
  }
  // One 25 ms interval: `n` video frames, then a receipt. `got` of the
  // interval's trial copies arrive (-1: all).
  bool interval(int n = 18, uint32_t lost = 0, uint32_t retried = 0, int got = -1, uint8_t heard_ago = 0,
                uint32_t seq_skip = 0, bool judged = true) {
    video(n);
    t += 25;
    if (copies && !got_seq.empty()) got = got_seq[got_i++ % got_seq.size()];
    trials += got < 0 ? copies : std::min<uint32_t>(copies, uint32_t(got));
    copies = 0;
    Receipt r;
    r.peer_epoch = kEpoch;
    r.highest = counter;
    r.trials = trials;
    r.heard_ago = heard_ago;
    Judgement j;
    j.judged = judged;
    j.delivered = uint32_t(n) - lost;
    j.lost = lost;
    j.retried = retried;
    seq += 1 + seq_skip;
    const bool ch = loop.on_receipt(r, seq, j, kEpoch, t);
    const bool ch2 = loop.tick(true, t);
    changes += ch + ch2;
    return ch || ch2;
  }
  // Clean intervals until the rate reaches `r` or `max` intervals pass.
  int climb_to(uint8_t r, int max = 400) {
    int i = 0;
    while (loop.rate() != r && i < max) {
      interval();
      i++;
    }
    return i;
  }
};

int main() {
  // Start at the floor and stay there with no video.
  {
    Sim s(4);
    CHECK(s.loop.rate() == RateLoop::kFloor);
    CHECK(!s.loop.tick(true, 0) && s.loop.rate() == 2);
    CHECK(!s.loop.on_video(1, 0));  // no batch before a receipt opened one
  }
  // Clean link: climbs one rate at a time to home and never above it.
  {
    Sim s(4);
    s.interval();  // first receipt opens a batch
    const int n3 = s.climb_to(3);
    CHECK(s.loop.rate() == 3);
    // Three batches of 8 at one per 100 ms: no sooner than ~8 intervals.
    CHECK(n3 >= 8 && n3 <= 20);
    const int n4 = s.climb_to(4);  // a step discards the batch history: three new batches
    CHECK(n4 >= 8 && n4 <= 20);
    CHECK(s.loop.rate() == 4 && s.loop.steps_up() == 2 && s.changes == 2);
    for (int i = 0; i < 100; i++) s.interval();
    CHECK(s.loop.rate() == 4 && s.copies == 0);  // at home: no trials
    for (int i = 0; i < 10; i++) CHECK(!s.loop.on_video(++s.counter, s.t));
  }
  // Home MCS2: the floor is home, never a trial.
  {
    Sim s(2);
    for (int i = 0; i < 50; i++) s.interval();
    CHECK(s.loop.rate() == 2 && s.trials == 0);
  }
  // A batch is exactly 8 copies, and closes only once `highest` passes the
  // last copy.
  {
    Sim s(5);
    s.interval();
    s.video(20);
    CHECK(s.copies == 8);
  }
  // A batch closes only at a receipt whose `highest` passed its last copy: a
  // receipt that arrives while the copies are still queued does not judge it.
  {
    Sim s(5);
    s.interval();
    for (int b = 0; b < 3; b++) {
      s.video(18);
      Receipt r;
      r.peer_epoch = kEpoch;
      r.highest = s.counter - 10;  // exactly the last copied frame: not yet past it
      r.trials = s.trials;         // nor their copies
      Judgement j;
      j.judged = true;
      j.delivered = 6;
      s.t += 25;
      CHECK(!s.loop.on_receipt(r, ++s.seq, j, kEpoch, s.t));
      s.trials += s.copies;
      s.copies = 0;
      s.interval(0);  // now highest passes the copies, all 8 arrived
      s.interval(0);
      s.interval(0);
    }
    CHECK(s.loop.rate() == 3);
  }
  // 21 of 24 does not step up; 22 of 24 does.
  {
    Sim s(4);
    s.interval();
    for (int i = 0; i < 60; i++) s.interval(18, 0, 0, 7);  // every batch 7 of 8
    CHECK(s.loop.rate() == 2 && s.loop.steps_up() == 0);
    Sim u(4);
    u.got_seq = {7, 7, 8};  // 22 of 24 over any three batches
    u.interval();
    for (int i = 0; i < 60 && u.loop.rate() == 2; i++) u.interval();
    CHECK(u.loop.rate() == 3 && u.got_i == 3);
  }
  // Trouble: 2 lost within 100 ms drops straight to the floor, and no batch
  // opens for 2 s.
  {
    Sim s(5);
    s.interval();
    s.climb_to(4);
    CHECK(s.loop.rate() == 4);
    s.interval(18, 1);
    CHECK(s.loop.rate() == 4);  // one loss is not trouble
    CHECK(s.interval(18, 1) && s.loop.rate() == 2 && s.loop.troubles() == 1);
    const uint32_t held = s.trials;
    for (int i = 0; i < 79; i++) {  // 1975 ms: not a copy
      s.interval();
      CHECK(s.trials == held && s.loop.rate() == 2);
    }
    for (int i = 0; i < 6; i++) s.interval();
    CHECK(s.trials > held);  // trials resume after 2 s
  }
  // Two single losses more than 100 ms apart are not trouble.
  {
    Sim s(5);
    s.interval();
    s.climb_to(3);
    s.interval(18, 1);
    for (int i = 0; i < 3; i++) s.interval();
    s.interval(18, 1);  // exactly 100 ms later: outside the window
    CHECK(s.loop.troubles() == 0 && s.loop.rate() >= 3);
  }
  // Loss after a receipt gap, or while the peer stopped hearing us, is an
  // outage: no step down. Nor is an unjudged (baseline) receipt.
  {
    Sim s(5);
    s.interval();
    s.climb_to(3);
    s.interval(18, 5, 0, -1, 0, 2);  // two receipts missing before this one
    CHECK(s.loop.rate() == 3);
    s.interval(18, 5, 0, -1, 1);     // heard_ago 1
    CHECK(s.loop.rate() == 3);
    s.interval(18, 5, 0, -1, 0, 0, false);
    CHECK(s.loop.rate() == 3 && s.loop.troubles() == 0);
    s.interval(18, 2);  // a clean one
    CHECK(s.loop.rate() == 2 && s.loop.troubles() == 1);
  }
  // Retry share: 20 % or more over at least 32 frames is trouble; under it
  // is not.
  {
    Sim s(5);
    s.interval();
    s.climb_to(3);
    s.interval(16, 0, 3);
    s.interval(16, 0, 3);  // 6 of 32 = 18.75 %
    CHECK(s.loop.rate() == 3);
    s.interval(16, 0, 3);
    CHECK(s.interval(16, 0, 4) && s.loop.rate() == 2);  // 7 of 32 = 21.9 %
  }
  // The share is judged over at least 32 frames: 4 of 16 (25 %) then 0 of
  // 16 is 12.5 %, not trouble.
  {
    Sim s(5);
    s.interval();
    s.climb_to(3);
    s.interval(16, 0, 4);
    s.interval(16, 0, 0);
    CHECK(s.loop.rate() == 3 && s.loop.troubles() == 0);
  }
  // A batch with no copies yet is not judged, whatever `highest` says.
  {
    Sim s(3);
    s.interval();
    for (int i = 0; i < 40 && s.loop.rate() == 2; i++) {
      s.interval(0);  // a receipt with no video in between
      s.interval();
    }
    CHECK(s.loop.rate() == 3);
  }
  // A floor event discards an open batch: the climb after it takes three
  // fresh batches.
  {
    Sim s(5);
    s.interval();
    s.climb_to(3);
    // Receipts until one opens a batch at MCS3, then hand all 8 copies over.
    for (int i = 0; i < 8 && s.copies == 0; i++) {
      s.interval(0);
      s.video(18);
    }
    CHECK(s.copies == 8);
    CHECK(s.loop.tick(true, s.t + 300) && s.loop.rate() == 2);  // silent
    s.t += 300;
    const int n = s.climb_to(3);
    CHECK(n >= 8);
  }
  // Floors from tick: no receipt for 300 ms, no video for 1 s, a link-up edge.
  {
    Sim s(5);
    s.interval();
    s.climb_to(3);
    s.video(18);
    CHECK(!s.loop.tick(true, s.t + 299));
    CHECK(s.loop.tick(true, s.t + 300) && s.loop.rate() == 2);
  }
  {
    Sim s(5);
    s.interval();
    s.climb_to(3);
    // Receipts keep coming, video stops.
    const uint64_t t0 = s.t;
    bool fell = false;
    while (!fell && s.t < t0 + 2000) fell = s.interval(0);
    // The last video went out at t0 - 25 (before the interval's receipt).
    CHECK(fell && s.t + 25 >= t0 + 1000 && s.t < t0 + 1000);
  }
  {
    Sim s(5);
    s.interval();
    s.climb_to(3);
    CHECK(!s.loop.tick(false, s.t));
    CHECK(s.loop.tick(true, s.t) && s.loop.rate() == 2);
  }
  // The peer restarts under an open batch: its trials counter drops, the
  // batch and history are discarded, the loop does not step on garbage.
  {
    Sim s(5);
    s.got_seq = {8};
    s.interval();
    while (s.got_i < 2) s.interval();  // two good batches of history
    s.loop.on_peer_restart();
    for (int i = 0; i < 5; i++) s.interval();  // one more good batch
    CHECK(s.got_i == 3 && s.loop.rate() == 2);  // the history before the restart is gone
    s.climb_to(3);
    CHECK(s.loop.rate() == 3);  // and it recovers
  }
  // Even without the restart notice, a `trials` that went backwards under a
  // batch is not read as a wrapped (huge, clamped to 8) arrival count.
  {
    RateLoop l(5);
    l.tick(true, 0);
    uint32_t c = 0, seq = 0;
    uint64_t t = 0;
    Judgement j;
    j.judged = true;
    for (int b = 0; b < 3; b++) {
      Receipt r;
      r.peer_epoch = kEpoch;
      r.highest = c;
      r.trials = 50;
      t += 100;
      l.on_receipt(r, ++seq, j, kEpoch, t);  // opens
      for (int i = 0; i < 9; i++) l.on_video(++c, t);  // 8 copies, then one more frame
      r.highest = c;                                     // passes the last copy
      r.trials = 3;
      t += 25;
      CHECK(!l.on_receipt(r, ++seq, j, kEpoch, t));
    }
    CHECK(l.rate() == 2 && l.steps_up() == 0);
  }
  // A receipt not about our epoch neither closes nor opens a batch.
  {
    RateLoop l(5);
    Receipt r;
    r.peer_epoch = 0;
    Judgement j;
    l.on_receipt(r, 1, j, kEpoch, 25);
    CHECK(!l.on_video(1, 30));
  }
  return check_done("rate");
}
