// SPDX-License-Identifier: GPL-2.0-or-later
// A whole link with no radio: two Links passing MPDUs in memory, 1 ms steps,
// receipts every 25 ms. Covers what the sender thread decides (ARCHITECTURE
// §5.2–§5.5, WIRE §6–§8): priority and rates, the rate loop's climb, link-up,
// the in-flight bound, an outage and its link-down flush, a peer restart.
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <memory>
#include <vector>

#include "check.h"
#include "now/link.h"

using namespace now;

namespace {

LinkConfig cfg(uint8_t role, uint32_t epoch, uint8_t home = 4, bool loop = true) {
  LinkConfig c;
  c.link_id = 0x5742;
  c.role = role;
  c.epoch = epoch;
  c.home = home;
  c.rate_loop = loop;
  return c;
}

// A datagram: the push time (ms) and a sequence number.
std::vector<uint8_t> dg(uint64_t t, uint32_t seq, size_t len = 1000) {
  std::vector<uint8_t> d(len);
  std::memcpy(d.data(), &t, 8);
  std::memcpy(d.data() + 8, &seq, 4);
  return d;
}

struct Air {
  std::unique_ptr<Link> a, b;  // a sends video and control, b only receives and receipts
  uint64_t t = 0;
  bool a_to_b = true, b_to_a = true;  // false: that direction is cut
  bool b_deaf_data = false;           // b hears receipts but not a's DATA (no ACK on air)
  int handover_every = 1;             // the air takes one DATA frame per this many ms (1: unlimited)
  int drop_every = 0;                 // lose every Nth DATA frame on the air (0: none)
  uint64_t data_aired = 0;
  Statement stmt;                     // a's last statement (every 100 ms)
  bool ever_short = false;
  uint32_t seq = 0;
  // At b:
  uint64_t video = 0, control = 0, max_age = 0, trials_aired = 0;
  uint32_t last_seq = 0;
  bool in_order = true;
  // At a:
  uint64_t handed[2] = {}, video_at_floor = 0, control_not_floor = 0;
  uint8_t last_video_mcs = 0;
  uint64_t trial_not_group = 0, judged_across_change = 0, rc_seen = 0;

  Air(uint8_t home = 4, bool loop = true)
      : a(std::make_unique<Link>(cfg(0, 0xA1, home, loop))), b(std::make_unique<Link>(cfg(1, 0xB1))) {}

  void to_b(const std::vector<uint8_t>& f, bool data) {
    if (!a_to_b || (data && b_deaf_data)) return;
    if (data && drop_every && ++data_aired % uint64_t(drop_every) == 0) return;
    auto r = b->on_frame(f.data(), f.size(), t);
    if (r.v.kind != Verdict::Kind::Deliver) return;
    (r.v.video ? video : control)++;
    uint64_t pt;
    uint32_t s;
    std::memcpy(&pt, r.v.payload, 8);
    std::memcpy(&s, r.v.payload + 8, 4);
    if (r.v.video) {
      max_age = std::max(max_age, t - pt);
      in_order &= s > last_seq;
      last_seq = s;
    }
  }

  // One millisecond. `video_every` / `control_every`: push a datagram every
  // that many ms (0: none).
  void step(int video_every = 2, int control_every = 0) {
    t++;
    if (video_every && t % uint64_t(video_every) == 0) a->push(Stream::Video, dg(t, ++seq), t);
    if (control_every && t % uint64_t(control_every) == 0) a->push(Stream::Control, dg(t, 0, 50), t);
    if (t % 25 == 0) {
      const auto ra = a->receipt_frame(), rb = b->receipt_frame();
      to_b(ra, false);
      if (b_to_a) {
        // WIRE §8: the first receipt after a rate change sets the baseline,
        // it is not judged across the change.
        const bool changed = a->rate_changes() != rc_seen;
        const auto r = a->on_frame(rb.data(), rb.size(), t);
        if (changed && r.v.kind == Verdict::Kind::Receipt) {
          judged_across_change += r.j.judged;
          rc_seen = a->rate_changes();
        }
      }
    }
    if (t % 100 == 0) {
      stmt = a->statement(t);
      ever_short |= a->is_short();
    }
    Handover h;
    const bool air_free = handover_every <= 1 || t % uint64_t(handover_every) == 0;
    while (air_free && a->next(t, true, &h) == Link::Next::Frame) {
      handed[size_t(h.stream)]++;
      if (h.stream == Stream::Video) {
        last_video_mcs = h.mcs;
        video_at_floor += h.mcs == RateLoop::kFloor;
      } else {
        control_not_floor += h.mcs != RateLoop::kFloor;
      }
      to_b(h.mpdu, true);
      if (handover_every > 1) {  // one frame per slot on a limited air
        if (!h.trial_mpdu.empty()) to_b(h.trial_mpdu, true);
        break;
      }
      if (!h.trial_mpdu.empty()) {
        trials_aired++;
        const Mac g = group_addr(0x5742);
        trial_not_group += std::memcmp(h.trial_mpdu.data() + 4, g.data(), 6) != 0;  // addr1
        to_b(h.trial_mpdu, true);
      }
    }
  }
  void run(int ms, int video_every = 2, int control_every = 0) {
    for (int i = 0; i < ms; i++) step(video_every, control_every);
  }
};

}  // namespace

int main() {
  // Healthy: link up within a few receipts, the loop climbs to home and stays,
  // control at the floor, everything delivered once up, in order, fresh.
  {
    Air air(4);
    air.run(100);
    CHECK(air.a->sender().link_up(air.t));
    const uint64_t v0 = air.video, h0 = air.handed[1];
    air.run(3000, 2, 100);
    CHECK(air.video - v0 == air.handed[1] - h0 && air.handed[1] - h0 >= 1490);
    CHECK(air.control == air.handed[0] && air.control >= 29 && air.control_not_floor == 0);
    CHECK(air.last_video_mcs == 4 && air.a->loop().rate() == 4 && air.trials_aired > 0);
    CHECK(air.in_order && air.max_age <= 60);
    CHECK(air.a->loop().troubles() == 0 && air.a->sender().in_flight() < 32);
    CHECK(air.trial_not_group == 0 && air.a->rate_changes() >= 2 && air.judged_across_change == 0);
    CHECK(air.stmt.link_up && air.stmt.capacity_kbps == 8000 && air.stmt.queue_ms <= 2 && !air.a->is_short());
  }
  // Before link-up, video is flushed, not queued for later (§5.5).
  {
    Air air;
    air.b_to_a = false;
    air.run(500);
    CHECK(air.video == 0 && air.handed[1] == 0 && air.a->queues().stats().expired[1] >= 240);
  }
  // Control first, at the floor, ahead of queued video.
  {
    Air air;
    air.run(200);
    air.a->push(Stream::Video, dg(air.t, 9000), air.t);
    air.a->push(Stream::Control, dg(air.t, 0, 50), air.t);
    Handover h;
    CHECK(air.a->next(air.t, true, &h) == Link::Next::Frame && h.stream == Stream::Control && h.mcs == 2);
    CHECK(air.a->next(air.t, true, &h) == Link::Next::Frame && h.stream == Stream::Video);
    CHECK(air.a->next(air.t, false, &h) == Link::Next::None);  // pacer says no
  }
  // Fixed rate (bench cells 1–2): video at `home`, no trial copies.
  {
    Air air(5, false);
    air.run(2000);
    CHECK(air.last_video_mcs == 5 && air.trials_aired == 0 && air.video_at_floor == 0);
  }
  // A deaf peer (hears receipts, not DATA): handover stops at 32 in flight,
  // the loop holds the floor.
  {
    Air air;
    air.run(200);
    air.b_deaf_data = true;
    uint32_t max_in_flight = 0;
    for (int i = 0; i < 500; i++) {
      air.step();
      max_in_flight = std::max(max_in_flight, air.a->sender().in_flight());
    }
    CHECK(max_in_flight == 32);  // reached, never passed
    CHECK(air.a->loop().rate() == 2);
    // A write-off (peer hears us, nothing more delivered) reopens handover.
    CHECK(air.a->sender().write_offs() > 0);
  }
  // Outage both ways for 1.5 s: down within about a second, the queued video
  // flushed, then up again with fresh video and the loop climbing again.
  {
    Air air;
    air.run(1000);
    air.a_to_b = air.b_to_a = false;
    air.run(1500);
    CHECK(!air.a->sender().link_up(air.t) && air.a->loop().rate() == 2);
    CHECK(air.a->queues().video_age_ms(air.t) == 0);
    CHECK(!air.stmt.link_up && air.stmt.capacity_kbps == 0 && air.stmt.expired > 0);
    CHECK(!air.ever_short);  // an outage never makes the link short (§6)
    air.a_to_b = air.b_to_a = true;
    air.max_age = 0;
    const uint64_t v0 = air.video;
    air.run(2000);
    CHECK(air.a->sender().link_up(air.t) && air.video - v0 > 900);
    CHECK(air.max_age <= 60 && air.in_order);  // nothing stale after the outage
    CHECK(air.a->loop().rate() == 4);
    CHECK(air.stmt.link_up && air.stmt.capacity_kbps == 8000 && !air.a->is_short());
  }
  // Short: the floor cannot carry what is offered. The air takes one frame
  // every 2 ms (500/s) and loses one in ten (the loop stays at the floor);
  // 1000/s is offered. Capacity falls to the delivered rate, 450/s x 1000 B
  // = 3600 kbit/s, and returns to the cap 2 s after the offer drops.
  {
    Air air;
    air.handover_every = 2;
    air.drop_every = 10;
    air.run(1000, 1);
    CHECK(air.a->loop().rate() == 2 && air.a->is_short());
    CHECK(air.stmt.capacity_kbps >= 3400 && air.stmt.capacity_kbps <= 3800 && air.stmt.queue_ms >= 40);
    air.run(1800, 4);  // 250/s: the floor keeps up, the queue drains
    CHECK(air.a->is_short());
    air.run(300, 4);
    CHECK(!air.a->is_short() && air.stmt.capacity_kbps == 8000);
  }
  // Short with control flowing too: the figure is the video actually
  // delivered (control frames scaled out), within 10 %.
  {
    Air air;
    air.handover_every = 2;
    air.drop_every = 10;
    air.run(1000, 1, 4);
    const uint64_t v0 = air.video;
    air.run(1000, 1, 4);
    const uint64_t want = (air.video - v0) * 1000 * 8 / 1000;  // kbit/s over that second
    CHECK(air.a->is_short());
    CHECK(air.stmt.capacity_kbps * 10 >= want * 9 && air.stmt.capacity_kbps * 10 <= want * 11);
  }
  // A one-way outage (b stops hearing a, a still hears b's receipts) at the
  // floor: the queue backs up behind the bound, but it is an outage, not a
  // short link.
  {
    Air air;
    air.handover_every = 2;
    air.drop_every = 10;  // keeps the loop at the floor
    air.run(1000, 3);
    CHECK(air.a->loop().rate() == 2);
    air.a_to_b = false;
    air.ever_short = false;
    air.run(900, 3);
    CHECK(air.a->sender().link_up(air.t) && !air.ever_short && air.stmt.capacity_kbps == 8000);
  }
  // The receiving end restarts (a new epoch): the sender carries on.
  {
    Air air;
    air.run(1000);
    air.b = std::make_unique<Link>(cfg(1, 0xB2));
    const uint64_t v0 = air.video;
    air.run(2000);
    CHECK(air.video - v0 > 900 && air.a->sender().link_up(air.t) && air.a->loop().rate() == 4);
  }
  // The statement's `expired` is video only (operator, 2026-11-20).
  {
    Link l(cfg(0, 0xA1));
    l.push(Stream::Control, dg(0, 0, 50), 0);
    const Statement s = l.statement(300);  // control past its 200 ms deadline
    CHECK(l.queues().stats().expired[0] == 1 && s.expired == 0);
  }
  return check_done("link");
}
