// SPDX-License-Identifier: GPL-2.0-only
// A whole link with no radio: two Links passing MPDUs in memory, 1 ms steps,
// receipts every 25 ms. Covers what the sender thread decides (ARCHITECTURE
// §5.2–§5.5, WIRE §6–§8): priority and rates, link-up, no flow control on a
// lost receipt (D20), an outage and blind sending while down (D23), a slow air and the
// host deadline, a peer restart, the statement, and control under the PSK
// (D29) flowing both ways across restarts.
#include <algorithm>
#include <cstring>
#include <deque>
#include <cstdio>
#include <memory>
#include <vector>

#include "check.h"
#include "now/link.h"

using namespace now;

namespace {

LinkConfig cfg(uint8_t role, uint32_t epoch, uint8_t mode = 0) {
  LinkConfig c;
  c.link_id = 0x5742;
  c.role = role;
  c.epoch = epoch;
  c.mode = mode;
  c.psk = Psk{};  // the same key on both ends (D29); tests that need otherwise reset it
  c.ctl_nonce = epoch ^ 0x5A5A5A5A;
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
  int lose_rcpt_every = 0;            // lose every Nth receipt from b to a (0: none)
  int handover_every = 1;             // the air takes one DATA frame per this many ms (1: unlimited)
  bool hold = false;                  // D37: a reader that holds; offers wait in a 48-deep kernel queue
  std::deque<std::vector<uint8_t>> kernel;
  uint64_t stalled = 0;               // offers the encoder could not make: the kernel queue was full
  uint64_t rcpt_n = 0;
  Statement stmt;                     // a's last statement (every 100 ms)
  uint64_t up_not_cap = 0;            // statements saying anything but the cap while up, 0 while down
  uint32_t seq = 0;
  // At b:
  uint64_t video = 0, control = 0, max_age = 0;
  uint32_t last_seq = 0;
  bool in_order = true;
  // At a:
  uint64_t handed[2] = {}, video_not_mode = 0, control_not_floor = 0, max_queue_ms = 0;
  uint64_t blind = 0, blind_wrong = 0;  // D23: blind exactly while down, and then group-addressed

  explicit Air(uint8_t mode = 0) : a(std::make_unique<Link>(cfg(0, 0xA1, mode))), b(std::make_unique<Link>(cfg(1, 0xB1))) {}

  void to_b(const std::vector<uint8_t>& f, bool data) {
    if (!a_to_b || (data && b_deaf_data)) return;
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
    if (video_every && t % uint64_t(video_every) == 0) {
      if (!hold) a->push(Stream::Video, dg(t, ++seq), t);
      else if (kernel.size() < size_t(TxQueues::kVideoSocketQlen)) kernel.push_back(dg(t, ++seq));
      else stalled++;
    }
    while (hold && !kernel.empty() && !a->queues().video_full()) {
      a->push(Stream::Video, std::move(kernel.front()), t);
      kernel.pop_front();
    }
    if (control_every && t % uint64_t(control_every) == 0) a->push(Stream::Control, dg(t, 0, 50), t);
    if (t % Link::kReceiptIntervalMs == 0) {
      const auto ra = a->receipt_frame(), rb = b->receipt_frame();
      to_b(ra, false);
      const bool lost = lose_rcpt_every && ++rcpt_n % uint64_t(lose_rcpt_every) == 0;
      if (b_to_a && !lost) a->on_frame(rb.data(), rb.size(), t);
    }
    if (t % 100 == 0) {
      stmt = a->statement(t);
      up_not_cap += stmt.capacity_kbps != want_cap() || stmt.mode != a->mode();  // D39, D44, D46: the mode's cap, up or down
    }
    const bool air_free = handover_every <= 1 || t % uint64_t(handover_every) == 0;
    Handover h;
    while (air_free && a->next(t, &h) == Link::Next::Frame) {
      handed[size_t(h.stream)]++;
      blind += h.blind;
      const auto v = view_mpdu(h.mpdu.data(), h.mpdu.size());
      blind_wrong += h.blind == a->sender().link_up(t) || !v ||
                     v->addr1 != (h.blind ? group_addr(0x5742) : node_addr(0x5742, 1));
      // D23, D39, D44, D45: blind at the mode's video floor; up at the mode's video rate (D46: auto's rung's).
      const Mode& m = kModes[a->mode()];
      const uint8_t up_mcs = now_mode_auto(a->mode()) ? now_rungs[a->rung()].mcs : m.video;
      // An auto's from its lowest rung, not kModes: the table's entry is what this checks.
      const uint8_t blind_mcs = now_mode_auto(a->mode()) ? now_rungs[0].mcs : m.video_floor;
      if (h.stream == Stream::Video) video_not_mode += h.mcs != (h.blind ? blind_mcs : up_mcs);
      else control_not_floor += h.mcs != m.floor;
      to_b(h.mpdu, true);
      if (handover_every > 1) break;  // one frame per slot on a limited air
    }
    max_queue_ms = std::max<uint64_t>(max_queue_ms, a->queues().video_age_ms(t));
  }
  void run(int ms, int video_every = 2, int control_every = 0) {
    for (int i = 0; i < ms; i++) step(video_every, control_every);
  }
  uint32_t want_cap() const {
    return now_mode_auto(a->mode()) ? now_rungs[a->rung()].cap_kbps : kModes[a->mode()].cap_kbps;
  }
};

// Both ends push control every 5 ms and video every 2 ms; every frame and
// receipt reaches the other end. Counts control delivered at each end.
struct Duo {
  std::unique_ptr<Link> e[2];
  uint64_t t = 0, ctl[2] = {}, video[2] = {}, rc[2] = {};
  unsigned loss_pct = 0;  // each frame and receipt lost with this probability, both ways
  bool deaf0 = false;     // the camera (e[0]) hears nothing: its link goes down and it sends blind (D23)
  int rc_every = 0;       // the ground (e[1]) offers an RC datagram every this many ms (0: none)
  uint64_t rc_bad = 0;    // RC frames handed over not one below the floor (D32, D44) or not group-addressed
  uint32_t rng = 1;
  struct Heard {
    uint64_t t;
    JumpCmd j;
  };
  std::vector<std::vector<uint8_t>> texts[2];  // SET and SETTINGS payloads at each end (D51)
  std::vector<Heard> jumps[2];  // JUMP commands delivered at each end
  std::vector<uint64_t> modes[2];  // when a MODE command was delivered at each end; the camera (e[0]) applies it
  Duo(const LinkConfig& a, const LinkConfig& b) {
    e[0] = std::make_unique<Link>(a);
    e[1] = std::make_unique<Link>(b);
  }
  void deliver(int to, const std::vector<uint8_t>& f) {
    rng = rng * 1103515245u + 12345u;
    if ((loss_pct && (rng >> 16) % 100 < loss_pct) || (deaf0 && to == 0)) return;
    auto r = e[to]->on_frame(f.data(), f.size(), t);
    if (r.v.kind == Verdict::Kind::Command) {
      if (r.v.payload[0] == kCmdSet || r.v.payload[0] == kCmdSettings) texts[to].emplace_back(r.v.payload, r.v.payload + r.v.payload_len);
      if (const auto j = decode_jump(r.v.payload, r.v.payload_len)) jumps[to].push_back({t, *j});
      if (const auto m = decode_mode_cmd(r.v.payload, r.v.payload_len)) {
        modes[to].push_back(t);
        if (to == 0) e[0]->set_mode(m->mode);
      }
      return;
    }
    if (r.v.kind != Verdict::Kind::Deliver) return;
    (r.v.rc ? rc : r.v.video ? video : ctl)[to]++;
  }
  void run(int ms) {
    for (int i = 0; i < ms; i++) {
      t++;
      for (int s = 0; s < 2; s++) {
        if (t % 5 == 0) e[s]->push(Stream::Control, dg(t, 0, 40), t);
        if (t % 2 == 0) e[s]->push(Stream::Video, dg(t, 0, 200), t);
      }
      if (rc_every && t % uint64_t(rc_every) == 0) e[1]->push(Stream::Rc, {0xC8, 0x18, 0x16, uint8_t(t)}, t);
      if (t % Link::kReceiptIntervalMs == 0)
        for (int s = 0; s < 2; s++) deliver(1 - s, e[s]->receipt_frame());
      Handover h;
      for (int s = 0; s < 2; s++)
        while (e[s]->next(t, &h) == Link::Next::Frame) {
          if (h.stream == Stream::Rc)
            rc_bad += h.mcs != e[s]->floor_mcs() - 1 || view_mpdu(h.mpdu.data(), h.mpdu.size())->addr1 != group_addr(0x5742);
          deliver(1 - s, h.mpdu);
        }
    }
  }
  uint64_t moves(int s) const { return e[s]->receiver().drops(Drop::NewControlEpoch); }
};

}  // namespace

int main() {
  // Healthy: link up within a few receipts; everything delivered once up, in
  // order, the moment it is pushed; video at the mode's rate, control at the floor.
  {
    Air air;
    air.run(100);
    CHECK(air.a->sender().link_up(air.t));
    const uint64_t v0 = air.video, h0 = air.handed[1];
    air.run(3000, 2, 100);
    CHECK(air.video - v0 == air.handed[1] - h0 && air.handed[1] - h0 == 1500);
    CHECK(air.control == air.handed[0] && air.control >= 29);
    CHECK(air.video_not_mode == 0 && air.control_not_floor == 0);
    CHECK(air.in_order && air.max_age == 0 && air.max_queue_ms == 0);
    CHECK(air.stmt.link_up && air.stmt.capacity_kbps == 8000 && air.stmt.queue_ms == 0 && air.up_not_cap == 0);
  }
  // Lost receipts (1 in 10, more than the bench's worst 8 %) never hold
  // video back: every frame is handed over the moment it is pushed (D20).
  // The first design stalled here, once per lost receipt at the cap.
  {
    Air air;
    air.lose_rcpt_every = 10;
    air.run(100);
    air.max_queue_ms = 0;
    const uint64_t h0 = air.handed[1];
    air.run(5000, 1);  // 1000 frames/s
    CHECK(air.handed[1] - h0 == 5000 && air.max_queue_ms == 0 && air.max_age == 0);
    CHECK(air.a->sender().link_up(air.t) && air.up_not_cap == 0);
  }
  // A deaf peer (hears receipts, not DATA): the link stays up and handover
  // goes on; stale frames are the chip's to expire, not the host's to hold.
  {
    Air air;
    air.run(200);
    air.b_deaf_data = true;
    const uint64_t h0 = air.handed[1];
    air.run(1000);
    CHECK(air.handed[1] - h0 == 500 && air.a->sender().link_up(air.t) && air.max_queue_ms == 0);
  }
  // Before link-up, video goes blind (D23): group-addressed, and b hears it;
  // the statement still says 0.
  {
    Air air;
    air.b_to_a = false;
    air.run(500);
    CHECK(air.handed[1] == 250 && air.blind == 250 && air.blind_wrong == 0 && air.video == 250);
    CHECK(!air.stmt.link_up && air.stmt.capacity_kbps == 8000 && air.up_not_cap == 0);
    CHECK(air.video_not_mode == 0);  // blind at the 8 mode's video floor, MCS2
  }
  // Control first, at the floor, ahead of queued video, at the mode's rate.
  {
    Air air;
    air.run(200);
    air.a->push(Stream::Video, dg(air.t, 9000), air.t);
    air.a->push(Stream::Control, dg(air.t, 0, 50), air.t);
    Handover h;
    CHECK(air.a->next(air.t, &h) == Link::Next::Frame && h.stream == Stream::Control && h.mcs == kFloorMcs);
    CHECK(air.a->next(air.t, &h) == Link::Next::Frame && h.stream == Stream::Video && h.mcs == 4);
    CHECK(air.a->next(air.t, &h) == Link::Next::None);
  }
  // Outage both ways for 1.5 s: down within about a second, video keeps
  // going blind, statement 0; then up again, back to the peer address.
  {
    Air air;
    air.run(1000);
    const uint64_t b0 = air.blind;
    air.a_to_b = air.b_to_a = false;
    air.run(1500);
    CHECK(!air.a->sender().link_up(air.t) && air.a->queues().video_age_ms(air.t) == 0);
    CHECK(!air.stmt.link_up && air.stmt.capacity_kbps == 8000 && air.blind - b0 > 200);
    air.a_to_b = air.b_to_a = true;
    air.max_age = 0;
    const uint64_t v0 = air.video;
    air.run(2000);
    CHECK(air.a->sender().link_up(air.t) && air.video - v0 > 900);
    CHECK(air.max_age <= 20 && air.in_order);  // nothing older than the host deadline
    CHECK(air.stmt.link_up && air.stmt.capacity_kbps == 8000 && air.up_not_cap == 0 && air.blind_wrong == 0);
  }
  // The uplink alone fails (D23's case): a hears no receipts and goes down,
  // but b still hears every video frame, sent blind; the statement says 0.
  // When receipts return, the link comes up and video goes to the peer again.
  {
    Air air;
    air.run(1000);
    air.b_to_a = false;
    const uint64_t v0 = air.video;
    air.run(3000);
    CHECK(!air.a->sender().link_up(air.t) && !air.stmt.link_up && air.stmt.capacity_kbps == 8000);
    CHECK(air.video - v0 == 1500 && air.blind > 900 && air.in_order);
    air.b_to_a = true;
    air.run(500);
    const uint64_t b1 = air.blind;
    air.run(500);
    CHECK(air.a->sender().link_up(air.t) && air.blind == b1 && air.blind_wrong == 0 && air.up_not_cap == 0);
  }
  // The air carries less than is offered (one frame per 2 ms, 1000/s
  // offered) and the reader holds (D37): nothing expires or overflows, the
  // backlog waits in the kernel and the encoder stalls behind it, delivery
  // stays in order, and no datagram waits longer than the two queues take to
  // drain (36 at 2 ms). The statement still says the cap (D7).
  {
    Air air;
    air.handover_every = 2;
    air.hold = true;
    air.run(3000, 1);
    const auto& qs = air.a->queues().stats();
    CHECK(qs.expired[1] == 0 && qs.overflow[1] == 0 && air.stalled > 1000 && air.in_order);
    CHECK(air.video > 1400 && air.max_age <= 2 * (TxQueues::kVideoSocketQlen + TxQueues::kCap[1]) + 2);
    CHECK(air.stmt.link_up && air.stmt.capacity_kbps == 8000 && air.up_not_cap == 0);
  }
  // The same air with a reader that never holds (the bound as a guard): the
  // oldest is dropped, so nothing waits longer than the cap takes to drain.
  {
    Air air;
    air.handover_every = 2;
    air.run(3000, 1);
    CHECK(air.a->queues().stats().overflow[1] > 1000 && air.max_age <= 2 * TxQueues::kCap[1] + 2);
  }
  // The receiving end restarts (a new epoch): the sender carries on.
  {
    Air air;
    air.run(1000);
    air.b = std::make_unique<Link>(cfg(1, 0xB2));
    const uint64_t v0 = air.video;
    air.run(2000);
    CHECK(air.video - v0 > 900 && air.a->sender().link_up(air.t));
  }
  // D29: control both ways, then each end restarts in turn. A restart costs
  // the other end exactly one nonce move, never a loop, and control resumes
  // within a few receipts; video is never touched.
  {
    Duo d(cfg(0, 0xA1), cfg(1, 0xB1));
    d.run(1000);
    CHECK(d.ctl[0] > 150 && d.ctl[1] > 150 && d.moves(0) == 0 && d.moves(1) == 0);
    d.e[1] = std::make_unique<Link>(cfg(1, 0xB2));  // the ground restarts
    uint64_t c0 = d.ctl[0], c1 = d.ctl[1];
    d.run(1000);
    CHECK(d.moves(0) == 1 && d.moves(1) == 0);
    CHECK(d.ctl[0] - c0 > 150 && d.ctl[1] - c1 > 150);
    CHECK(d.e[0]->peer_key() == KeyMatch::Ours && d.e[1]->peer_key() == KeyMatch::Ours);  // D34: the camera's nonce moved
    d.e[0] = std::make_unique<Link>(cfg(0, 0xA2));  // then the camera
    c0 = d.ctl[0];
    c1 = d.ctl[1];
    d.run(1000);
    CHECK(d.moves(0) == 0 && d.moves(1) == 1);
    CHECK(d.ctl[0] - c0 > 150 && d.ctl[1] - c1 > 150);
    d.run(2000);  // and it stays settled
    CHECK(d.moves(0) == 0 && d.moves(1) == 1);
  }
  // A lossy air (20 % of frames and receipts lost each way, for 10 s): loss
  // alone never moves a nonce, and most control still gets through. Then one
  // restart under the same loss still costs exactly one move.
  {
    Duo d(cfg(0, 0xA1), cfg(1, 0xB1));
    d.loss_pct = 20;
    d.run(10000);
    CHECK(d.moves(0) == 0 && d.moves(1) == 0);
    CHECK(d.ctl[0] > 1400 && d.ctl[1] > 1400);  // of 2000 pushed each way
    CHECK(d.e[0]->receiver().drops(Drop::BadTag) == 0 && d.e[1]->receiver().drops(Drop::BadTag) == 0);
    d.e[1] = std::make_unique<Link>(cfg(1, 0xB4));
    const uint64_t c0 = d.ctl[0];
    d.run(5000);
    CHECK(d.moves(0) == 1 && d.moves(1) == 0 && d.ctl[0] - c0 > 600);
  }
  // D32, the RC slot: the frame is exactly WIRE §10's RC vector (group
  // address, flag 0x08, its own counter from 1, tagged for the peer's nonce),
  // handed over at kRcMcs, ahead of waiting control.
  {
    LinkConfig g;
    g.link_id = 0x1234;
    g.role = 1;
    g.epoch = 0x01020304;
    g.psk = Psk{};
    for (int i = 0; i < 16; i++) (*g.psk)[i] = uint8_t(i);
    Link l(g);
    CHECK(l.peer_key() == KeyMatch::Unknown);  // D34: no receipt yet
    LinkHeader rh;  // a receipt from the camera that announces nonce 0x11223344
    rh.type = kTypeReceipt;
    rh.epoch = 0xA1;
    rh.counter = 1;
    Receipt r;
    r.ctl_nonce = 0x11223344;
    r.heard_ago = 0;
    uint8_t b[kReceiptLen];
    encode_receipt(r, b);
    const auto rf = build_mpdu(group_addr(0x1234), node_addr(0x1234, 0), link_addr(0x1234), rh, b, sizeof b);
    l.on_frame(rf.data(), rf.size(), 0);
    CHECK(l.peer_nonce() == 0x11223344);
    CHECK(l.peer_key() == KeyMatch::Unknown);  // D34: its receipt carries no check (an older build)
    // ... and follows each later receipt: ours, another key (control held), ours again.
    for (const auto& [check, want] : {std::pair{key_check(*g.psk, r.ctl_nonce), KeyMatch::Ours},
                                      std::pair{key_check(*g.psk, r.ctl_nonce) ^ 1u, KeyMatch::Other},
                                      std::pair{key_check(*g.psk, r.ctl_nonce), KeyMatch::Ours}}) {
      r.key_check = check;
      rh.counter++;
      encode_receipt(r, b);
      const auto f = build_mpdu(group_addr(0x1234), node_addr(0x1234, 0), link_addr(0x1234), rh, b, sizeof b);
      l.on_frame(f.data(), f.size(), 0);
      CHECK(l.peer_key() == want && l.keyed() == (want == KeyMatch::Ours));
    }
    l.push(Stream::Control, std::vector<uint8_t>(30, 0x77), 1);
    l.push(Stream::Rc, {0xC8, 0x18, 0x16, 0x00}, 1);
    Handover h;
    CHECK(l.next(1, &h) == Link::Next::Frame && h.stream == Stream::Rc && h.mcs == 1 && h.counter == 1 && !h.blind);
    const std::vector<uint8_t> want = {
        0x08, 0x00, 0x00, 0x00, 0x03, 0x57, 0x4E, 0x12, 0x34, 0xFF, 0x02, 0x57, 0x4E, 0x12, 0x34, 0x01,
        0x02, 0x57, 0x4E, 0x12, 0x34, 0xFF, 0x00, 0x00, 0x4E, 0x30, 0x08, 0x00, 0x04, 0x03, 0x02, 0x01,
        0x01, 0x00, 0x00, 0x00, 0xC8, 0x18, 0x16, 0x00, 0xCC, 0x1C, 0x59, 0xF7, 0xEA, 0x0B, 0xC8, 0x9A};
    CHECK(h.mpdu == want);
    CHECK(l.next(1, &h) == Link::Next::Frame && h.stream == Stream::Control && h.mcs == 2 && h.counter == 1);  // then control
    // Pacing: a new RC 2 ms later waits for the 4 ms interval; rc_due_ms says when.
    l.push(Stream::Rc, {0xC8, 0x18, 0x16, 0x01}, 3);
    CHECK(l.next(3, &h) == Link::Next::None && l.rc_due_ms(3) == 5);
    l.push(Stream::Rc, {0xC8, 0x18, 0x16, 0x02}, 4);  // newer replaces it
    CHECK(l.next(5, &h) == Link::Next::Frame && h.stream == Stream::Rc && h.counter == 2 && h.mpdu[kHdrsLen + 3] == 0x02);
    CHECK(l.queues().stats().overflow[2] == 1 && l.rc_due_ms(5) == 0 && l.rc_sent() == 2);
  }
  // RC end to end: the ground offers RC every 2 ms (faster than the 4 ms
  // pace) with control and video both ways. RC arrives at about 250/s, always
  // group-addressed at kRcMcs, never through the receipt statistics (the
  // camera's frame counter shows no loss), with control alongside.
  {
    Duo d(cfg(0, 0xA1), cfg(1, 0xB1));
    d.rc_every = 2;
    d.run(2000);
    CHECK(d.rc[0] > 450 && d.rc[0] <= 501 && d.rc_bad == 0);  // 2 s at one per 4 ms at most
    CHECK(d.e[0]->receiver().rc_lost() == 0 && d.e[0]->receiver().rc_delivered() == d.rc[0]);
    CHECK(d.e[1]->queues().stats().overflow[2] > 400 && d.e[1]->rc_sent() == d.rc[0]);
    CHECK(d.e[0]->receiver().unique() > 350 && d.e[0]->receiver().highest() == d.e[0]->receiver().unique());
    CHECK(d.ctl[0] > 350);
  }
  // Both restart at once: nothing to move on either side.
  {
    Duo d(cfg(0, 0xA1), cfg(1, 0xB1));
    d.run(500);
    d.e[0] = std::make_unique<Link>(cfg(0, 0xA3));
    d.e[1] = std::make_unique<Link>(cfg(1, 0xB3));
    d.run(1000);
    CHECK(d.moves(0) == 0 && d.moves(1) == 0 && d.ctl[0] > 150 && d.ctl[1] > 150);
  }
  // Different keys: no control either way; video flows as before (D28).
  // (A tag under the wrong key is refused: receiver_test.)
  {
    LinkConfig a = cfg(0, 0xA1), b = cfg(1, 0xB1);
    b.psk = Psk{1};
    Duo d(a, b);
    d.rc_every = 2;
    d.run(1000);
    CHECK(d.e[1]->rc_sent() <= 1 && d.rc[0] == 0);  // RC held too (at most one before the first receipt's check)
    CHECK(d.ctl[0] == 0 && d.ctl[1] == 0 && d.video[0] > 400 && d.video[1] > 400);
    // D34: each end knows from the other's receipts, so neither airs control
    // the other would only drop: it expires in the queue, as with no key.
    CHECK(d.e[0]->peer_key() == KeyMatch::Other && d.e[1]->peer_key() == KeyMatch::Other && !d.e[0]->keyed());
    CHECK(d.e[0]->receiver().drops(Drop::BadTag) == 0 && d.e[1]->receiver().drops(Drop::BadTag) == 0);
    for (int i = 0; i < 2; i++) {
      const QueueStats& qs = d.e[i]->queues().stats();
      CHECK(qs.expired[0] + qs.overflow[0] > 150);
    }
  }
  // One end without a key: its receipts say nonce 0, so the keyed end's
  // control waits in its queue and expires there; the keyless end sends no
  // control at all. Video flows. (At 200/s the 32-deep queue overflows before
  // the 200 ms deadline, so most go as overflow.)
  {
    LinkConfig a = cfg(0, 0xA1), b = cfg(1, 0xB1);
    b.psk.reset();
    Duo d(a, b);
    d.run(1000);
    CHECK(d.ctl[0] == 0 && d.ctl[1] == 0 && d.video[0] > 400 && d.video[1] > 400);
    CHECK(d.e[0]->peer_nonce() == 0 && d.e[1]->peer_nonce() != 0);
    CHECK(d.e[0]->peer_key() == KeyMatch::None && d.e[1]->peer_key() == KeyMatch::Unknown);  // D34
    const QueueStats& qs = d.e[0]->queues().stats();
    CHECK(qs.expired[0] + qs.overflow[0] > 150 && d.e[1]->receiver().drops(Drop::NoKey) == 0);
  }
  // The statement's `expired` is video only, like `queue_ms`.
  {
    Link l(cfg(0, 0xA1));
    l.push(Stream::Control, dg(0, 0, 50), 0);
    const Statement s = l.statement(300);  // control past its 200 ms deadline
    CHECK(l.queues().stats().expired[0] == 1 && s.expired == 0);
  }
  // D32: the ground's JUMP, every kCmdRepeatMs until the deadline, ahead of
  // everything, each with the time left at handover; delivered as a command,
  // never as control. Without the key, no command is sent.
  {
    Duo d(cfg(0, 101), cfg(1, 202));
    d.run(300);
    const uint64_t ctl0 = d.ctl[0], deadline = d.t + 500;
    d.e[1]->announce_jump(44, deadline);
    CHECK(d.e[1]->cmd_due_ms(d.t) == d.t);
    d.run(700);
    const auto& J = d.jumps[0];
    CHECK(J.size() == 10 && d.jumps[1].empty());
    bool ok = true;
    for (size_t k = 0; k < J.size(); k++)
      ok = ok && J[k].j.ch == 44 && J[k].t + J[k].j.ms_left == deadline && (k == 0 || J[k].t - J[k - 1].t == Link::kCmdRepeatMs);
    CHECK(ok && !J.empty() && J.front().j.ms_left == 499);
    CHECK(d.ctl[0] > ctl0 && d.e[1]->cmd_due_ms(d.t) == 0);  // control still flowed; the jump is over
    LinkConfig a = cfg(0, 303), b = cfg(1, 404);
    b.psk.reset();
    Duo n(a, b);
    n.run(300);
    n.e[1]->announce_jump(44, n.t + 500);
    CHECK(n.e[1]->cmd_due_ms(n.t) == 0);
    n.run(700);
    CHECK(n.jumps[0].empty());
    n.e[1]->announce_mode(1, n.t + 500);  // nor a MODE (D39)
    CHECK(n.e[1]->cmd_due_ms(n.t) == 0);
    n.run(700);
    CHECK(n.modes[0].empty() && n.e[0]->mode() == 0);
  }
  // D39, D45: the modes on one link, changed live. In each the statement
  // says the mode's cap while up; video goes at the mode's video rate, and at
  // its video floor while blind; control stays at the floor. A change takes
  // from one frame to the next, with nothing lost, held or reordered across it.
  {
    // The rates are D45's: the 8 and 12 modes' video at MCS4, blind at their
    // floors (D39); the range mode everything at MCS1 (D44).
    CHECK(kModes[0].cap_kbps == 8000 && kModes[0].floor == 2 && kModes[0].video_floor == 2 && kModes[0].video == 4);
    CHECK(kModes[1].cap_kbps == 12000 && kModes[1].floor == 2 && kModes[1].video_floor == 3 && kModes[1].video == 4);
    CHECK(kModes[2].cap_kbps == 4000 && kModes[2].floor == 1 && kModes[2].video_floor == 1 && kModes[2].video == 1);
    // D46: auto, the fourth, everything but video at MCS1; its cap and video rate are its rung's.
    CHECK(NOW_MODE_AUTO == 3 && kModes[3].floor == 1 && kModes[3].video_floor == 1);
    // D46 (2026-12-15): AUTO 60, the fifth: control at MCS1, blind video at MCS1, its lowest rung's.
    CHECK(kNumModes == 6 && NOW_MODE_AUTO60 == 4 && kModes[4].floor == 1 && kModes[4].video_floor == 1);
    CHECK(now_mode_auto(3) && now_mode_auto(4) && !now_mode_auto(2) && !now_mode_auto(NOW_MODE_UNKNOWN));
    for (const uint8_t am : {uint8_t(NOW_MODE_AUTO), uint8_t(NOW_MODE_AUTO60)})
      CHECK(kModes[am].video_floor == now_rungs[0].mcs);
    Air air;
    air.run(1000);
    for (const uint8_t m : {uint8_t(1), uint8_t(0), uint8_t(1)}) {
      CHECK(air.a->set_mode(m) && air.a->mode() == m);
      air.run(1000, 2, 100);
      CHECK(air.stmt.capacity_kbps == kModes[m].cap_kbps && air.a->video_mcs() == kModes[m].video);
    }
    CHECK(air.video == air.handed[1] && air.in_order && air.max_queue_ms == 0);
    air.b_to_a = false;  // the return path fails in the 12 mode: blind, at MCS3
    air.run(3000, 2, 100);
    CHECK(!air.stmt.link_up && air.stmt.capacity_kbps == 12000 && air.blind > 500);  // D44: the cap while down
    CHECK(air.video_not_mode == 0 && air.control_not_floor == 0 && air.up_not_cap == 0 && air.blind_wrong == 0);
    CHECK(!air.a->set_mode(kNumModes) && air.a->mode() == 1);  // not a mode: unchanged
    // D44: the range mode sends everything at MCS1, blind too, and states its
    // cap up or down.
    Air range(2);
    range.run(1000, 2, 100);
    CHECK(range.a->video_mcs() == 1 && range.a->floor_mcs() == 1 && range.stmt.link_up && range.stmt.capacity_kbps == 4000);
    range.b_to_a = false;
    range.run(3000, 2, 100);
    CHECK(!range.stmt.link_up && range.blind > 500 && range.stmt.capacity_kbps == 4000);
    CHECK(range.video_not_mode == 0 && range.control_not_floor == 0 && range.up_not_cap == 0 && range.blind_wrong == 0);
  }
  // D46: auto. The link never picks a rung; the camera sets one, and from the
  // next frame video goes at its MCS and the statement says its cap, with
  // nothing lost, held or reordered across a step, up the ladder and down.
  // Control at MCS1 throughout; blind video at MCS1 with the rung's cap.
  {
    Air au(NOW_MODE_AUTO);
    CHECK(au.a->rung() == 0 && au.a->video_mcs() == 1 && au.a->floor_mcs() == 1);
    au.run(1000, 2, 100);
    CHECK(au.stmt.link_up && au.stmt.capacity_kbps == 4000 && au.stmt.mode == NOW_MODE_AUTO);
    for (const uint8_t g : {1, 2, 3, 4, 3, 2, 1, 0, 4}) {
      CHECK(au.a->set_rung(g) && au.a->rung() == g && au.a->video_mcs() == now_rungs[g].mcs);
      au.run(500, 2, 100);
      CHECK(au.stmt.capacity_kbps == now_rungs[g].cap_kbps && au.a->cap_kbps() == now_rungs[g].cap_kbps);
    }
    CHECK(au.video == au.handed[1] && au.in_order && au.max_queue_ms == 0);
    CHECK(!au.a->set_rung(NOW_RUNGS) && au.a->rung() == 4);  // not a rung: unchanged
    au.b_to_a = false;  // down on the top rung: blind at MCS1, the rung's cap still stated
    au.run(3000, 2, 100);
    CHECK(!au.stmt.link_up && au.blind > 500 && au.stmt.capacity_kbps == 18000);
    CHECK(au.video_not_mode == 0 && au.control_not_floor == 0 && au.up_not_cap == 0 && au.blind_wrong == 0);
    // Out of auto and back: the rung has no say outside it, and auto starts on its lowest.
    CHECK(au.a->set_mode(1) && !au.a->set_rung(2) && au.a->video_mcs() == 4 && au.a->cap_kbps() == 12000);
    CHECK(au.a->set_mode(NOW_MODE_AUTO) && au.a->rung() == 0 && au.a->cap_kbps() == 4000);
    CHECK(au.a->set_rung(0, true) && au.a->set_mode(1) && au.a->set_mode(NOW_MODE_AUTO) && !au.a->probing());
  }
  // D46 (2026-12-15), AUTO 60 (mode 4): it starts on the first rung, as
  // AUTO 50, and comes back to it; blind video goes at its MCS1. Control
  // stays at MCS1; a switch between the two autos starts on the lowest rung,
  // and the other modes are as they were.
  {
    Air au(NOW_MODE_AUTO60);
    CHECK(au.a->rung() == 0 && au.a->video_mcs() == 1 && au.a->cap_kbps() == 4000 && au.a->floor_mcs() == 1);
    au.run(1000, 2, 100);
    CHECK(au.stmt.link_up && au.stmt.capacity_kbps == 4000 && au.stmt.mode == NOW_MODE_AUTO60);
    CHECK(au.a->set_rung(0, true) && au.a->video_mcs() == 2 && au.a->cap_kbps() == 4000);
    CHECK(au.a->set_rung(4) && au.a->set_rung(0) && !au.a->probing());
    au.b_to_a = false;  // down: blind at the lowest rung's MCS1, its cap stated
    au.run(3000, 2, 100);
    CHECK(!au.stmt.link_up && au.blind > 500 && au.stmt.capacity_kbps == 4000);
    CHECK(au.video_not_mode == 0 && au.control_not_floor == 0 && au.up_not_cap == 0 && au.blind_wrong == 0);
    CHECK(au.a->set_mode(2) && au.a->video_mcs() == 1 && au.a->cap_kbps() == 4000);  // the range mode: MCS1 still
    au.run(500, 2, 100);
    CHECK(au.video_not_mode == 0);  // and its blind video at MCS1
    CHECK(au.a->set_mode(NOW_MODE_AUTO60) && au.a->rung() == 0 && au.a->cap_kbps() == 4000);
    // AUTO 60 -> AUTO 50 on rung 3 and back: each starts on the lowest rung.
    CHECK(au.a->set_rung(2) && au.a->set_mode(NOW_MODE_AUTO) && au.a->rung() == 0 && au.a->set_rung(2));
    CHECK(au.a->set_mode(NOW_MODE_AUTO60) && au.a->rung() == 0);
    au.run(500, 2, 100);
    CHECK(au.video_not_mode == 0 && au.up_not_cap == 0);
    Link top(cfg(0, 0xA1, NOW_MODE_AUTO60));
    CHECK(top.set_rung(NOW_RUNGS - 1) && top.video_mcs() == 5 && !top.set_rung(NOW_RUNGS - 1, true) && top.set_rung(0));
  }
  // The ground's MODE command: repeated like a JUMP, never delivered as
  // control; the camera takes the first copy, and its link headers then tell
  // the ground. The ground has no mode of its own.
  {
    Duo d(cfg(0, 101), cfg(1, 202));
    d.run(300);
    CHECK(d.e[1]->peer_cap_kbps(d.t) == 8000 && d.e[0]->peer_cap_kbps(d.t) == 8000);
    const uint64_t ctl0 = d.ctl[0], t0 = d.t;
    d.e[1]->announce_mode(1, d.t + 500);
    CHECK(d.e[1]->cmd_due_ms(d.t) == d.t);
    d.run(700);
    const auto& M = d.modes[0];
    bool ok = M.size() == 10 && d.modes[1].empty() && M.front() == t0 + 1;
    for (size_t k = 1; k < M.size(); k++) ok = ok && M[k] - M[k - 1] == Link::kCmdRepeatMs;
    CHECK(ok && d.jumps[0].empty() && d.ctl[0] > ctl0 && d.e[1]->cmd_due_ms(d.t) == 0);
    CHECK(d.e[0]->mode() == 1 && d.e[0]->cap_kbps() == 12000 && d.e[1]->peer_cap_kbps(d.t) == 12000);
    CHECK(d.e[1]->mode() == 0 && d.e[0]->peer_cap_kbps(d.t) == 8000);
    d.e[1]->announce_mode(0, d.t + 500);  // and back
    d.run(100);
    CHECK(d.e[0]->mode() == 0 && d.e[1]->peer_cap_kbps(d.t) == 8000);
    {  // D51: a text each way, a camera's too; what counts and what is delivered stay as they are
      const uint64_t c0 = d.ctl[0], c1 = d.ctl[1];
      std::vector<uint8_t> big(kCmdMaxLen, 'a');
      big[0] = kCmdSettings;
      d.e[0]->announce_text(big, d.t + 150);
      d.e[1]->announce_text({kCmdSet, 7, 'a', '=', '1'}, d.t + 500);
      d.run(700);
      CHECK(d.texts[1].size() == 3 && d.texts[1][0] == big);
      CHECK(d.texts[0].size() == 10 && d.texts[0][9] == std::vector<uint8_t>({kCmdSet, 7, 'a', '=', '1'}));
      CHECK(d.jumps[0].empty() && d.jumps[1].empty() && d.modes[0].size() == 12 && d.modes[1].empty());
      CHECK(d.ctl[0] >= c0 && d.ctl[1] >= c1);
      big.push_back('a');
      d.e[0]->announce_text(big, d.t + 150);  // too long: not sent
      CHECK(d.e[0]->cmd_due_ms(d.t) == 0);
    }
    d.e[1]->announce_jump(44, d.t + 500);  // one command at a time: a jump replaces the mode's repeats
    d.run(700);
    CHECK(d.modes[0].size() == 12 && d.jumps[0].size() == 10);
    // D44: in the range mode the ground's rates follow the camera's: its
    // receipts and control at MCS1, its RC slot at MCS0 (Duo counts RC
    // handed over at another rate than one below the sender's floor).
    CHECK(d.e[1]->floor_mcs() == 2 && d.e[0]->floor_mcs() == 2);
    d.e[1]->announce_mode(2, d.t + 500);
    d.run(100);
    CHECK(d.e[0]->mode() == 2 && d.e[1]->peer_cap_kbps(d.t) == 4000);
    CHECK(d.e[0]->floor_mcs() == 1 && d.e[0]->video_mcs() == 1 && d.e[1]->floor_mcs() == 1);
    d.rc_every = 4;
    d.run(200);
    CHECK(d.rc_bad == 0 && d.e[1]->rc_sent() > 30);
    d.e[1]->announce_mode(0, d.t + 500);  // and back: the ground's floor with it
    d.run(100);
    CHECK(d.e[0]->mode() == 0 && d.e[1]->floor_mcs() == 2 && d.rc_bad == 0);
    // D46: auto, as the range mode: the ground's receipts and control at MCS1
    // and its RC slot at MCS0 on every rung. The camera's DATA carries its
    // rung (WIRE §3 flags), which the ground reports and does not follow; the
    // camera's receipts, which carry none, leave it.
    CHECK(d.e[1]->peer_rung(d.t) == 0);
    d.e[1]->announce_mode(NOW_MODE_AUTO, d.t + 500);
    d.run(100);
    CHECK(d.e[0]->mode() == NOW_MODE_AUTO && d.e[1]->floor_mcs() == 1 && d.e[0]->floor_mcs() == 1);
    CHECK(d.e[1]->peer_rung(d.t) == 1 && d.e[1]->peer_cap_kbps(d.t) == 4000);
    CHECK(d.e[0]->set_rung(4) && d.e[0]->video_mcs() == 5 && d.e[1]->floor_mcs() == 1);
    const uint64_t rc0 = d.e[1]->rc_sent();
    d.run(200);
    CHECK(d.rc_bad == 0 && d.e[1]->rc_sent() > rc0 + 30);
    CHECK(d.e[1]->peer_rung(d.t) == 5 && d.e[1]->peer_cap_kbps(d.t) == 18000 && d.e[1]->floor_mcs() == 1);
    CHECK(d.e[0]->set_rung(1));
    d.run(100);
    CHECK(d.e[1]->peer_rung(d.t) == 2 && d.e[1]->peer_cap_kbps(d.t) == 6000 && d.e[0]->peer_rung(d.t) == 0);
    CHECK(!d.e[1]->cam_probing(d.t));
    // The probe: video at the next rung's MCS on this rung's cap, the ground told.
    CHECK(d.e[0]->set_rung(1, true) && d.e[0]->video_mcs() == 3 && d.e[0]->cap_kbps() == 6000);
    d.run(100);
    CHECK(d.e[1]->peer_rung(d.t) == 2 && d.e[1]->cam_probing(d.t) && d.e[1]->peer_cap_kbps(d.t) == 6000 && d.rc_bad == 0);
    CHECK(d.e[0]->cam_rung(d.t) == 2 && d.e[0]->cam_probing(d.t) && d.e[1]->cam_rung(d.t) == 2);  // the same on both ends
    CHECK(!d.e[0]->set_rung(NOW_RUNGS - 1, true) && d.e[0]->probing());  // nothing above the top: unchanged
    CHECK(d.e[0]->set_rung(1));
    d.run(100);
    CHECK(!d.e[1]->cam_probing(d.t) && d.e[0]->video_mcs() == 2);
    // No DATA frame for kPeerRungMs (a fade: the camera is on its lowest
    // rung): the ground no longer knows the rung, nor so the cap; the mode stays.
    CHECK(d.e[1]->peer_rung(d.t + Link::kPeerRungMs) == 0 && d.e[1]->peer_cap_kbps(d.t + Link::kPeerRungMs) == 0);
    CHECK(d.e[1]->peer_mode() == NOW_MODE_AUTO && !d.e[1]->cam_probing(d.t + Link::kPeerRungMs));
    // AUTO 60 from the ground: the camera starts on rung 1, the ground's
    // receipts and RC stay at MCS1 and MCS0, and it reads the rung.
    d.e[1]->announce_mode(NOW_MODE_AUTO60, d.t + 500);
    d.run(100);
    CHECK(d.e[0]->mode() == NOW_MODE_AUTO60 && d.e[0]->rung() == 0 && d.e[1]->floor_mcs() == 1 && d.rc_bad == 0);
    CHECK(d.e[1]->peer_mode() == NOW_MODE_AUTO60 && d.e[1]->peer_rung(d.t) == 1 && d.e[1]->peer_cap_kbps(d.t) == 4000);
    d.e[1]->announce_mode(0, d.t + 500);
    d.run(100);
    CHECK(d.e[0]->mode() == 0 && d.e[1]->floor_mcs() == 2 && d.rc_bad == 0);
    CHECK(d.e[1]->peer_rung(d.t) == 0 && d.e[1]->peer_cap_kbps(d.t) == 8000);
    // D23: a ground knows when its camera sends blind, in any mode, from the
    // group address of its frames; the RC slot, always group-addressed, does
    // not make the ground look blind to the camera.
    CHECK(!d.e[1]->peer_blind(d.t) && !d.e[0]->peer_blind(d.t) && d.e[1]->rc_sent() > 0);
    d.deaf0 = true;
    d.run(2000);
    CHECK(!d.e[0]->sender().link_up(d.t) && d.e[1]->peer_blind(d.t) && !d.e[1]->peer_blind(d.t + Link::kPeerRungMs));
    d.deaf0 = false;
    d.run(500);
    CHECK(d.e[0]->sender().link_up(d.t) && !d.e[1]->peer_blind(d.t));
    // A restarted ground learns the camera's mode from its first frame.
    Link g(cfg(1, 505));
    CHECK(g.peer_cap_kbps(0) == 0 && g.floor_mcs() == 2);
    Link cam(cfg(0, 606, 1));
    const auto rf = cam.receipt_frame();
    g.on_frame(rf.data(), rf.size(), 1);
    CHECK(g.peer_cap_kbps(1) == 12000 && g.floor_mcs() == 2);
    {  // D52: a receipt says how its sender hears the peer, in the flags; 0 and what no reading is: not said
      auto said = [&](int dbm, int raw = -1) {
        auto f = g.receipt_frame(int8_t(dbm));
        if (raw >= 0) f[kDot11Len + 2] = uint8_t(raw);
        const auto x = cam.on_frame(f.data(), f.size(), 1);
        return x.v.kind == Verdict::Kind::Receipt ? int(x.v.receipt.heard_dbm) : 1;
      };
      CHECK(said(-47) == -47 && said(-1) == -1 && said(-127) == -127 && said(0) == 0 && said(0, 128) == 0 && said(0, 255) == 0);
    }
    // ... and its rates with it (D44); a mode this build has not: mode 0's.
    Link far(cfg(0, 707, 2));
    auto ff = far.receipt_frame();
    g.on_frame(ff.data(), ff.size(), 2);
    CHECK(g.peer_cap_kbps(2) == 4000 && g.floor_mcs() == 1);
    ff = far.receipt_frame();
    ff[kDot11Len + 3] = 9;  // the link header's mode byte (WIRE §3)
    g.on_frame(ff.data(), ff.size(), 3);
    CHECK(g.peer_cap_kbps(3) == 0 && g.floor_mcs() == 2);
  }
  // An ear hands every receipt over twice: the stale copy carries no rung or
  // blind flag and leaves those of the peer's last DATA frame as they were.
  {
    Link g(cfg(1, 707));
    LinkHeader dh;
    dh.type = kTypeData;
    dh.flags = uint8_t(kFlagVideo | (3 << kFlagRungShift));
    dh.mode = NOW_MODE_AUTO;
    dh.epoch = 0xB1;
    dh.counter = 1;
    const uint8_t pl[10] = {};
    const auto df = build_mpdu(group_addr(0x5742), node_addr(0x5742, 0), link_addr(0x5742), dh, pl, sizeof pl);
    g.on_frame(df.data(), df.size(), 10);
    CHECK(g.peer_rung(10) == 3 && g.peer_blind(10));
    LinkHeader rh;
    rh.type = kTypeReceipt;
    rh.mode = NOW_MODE_AUTO;
    rh.epoch = 0xB1;
    rh.counter = 1;
    Receipt r;
    uint8_t b[kReceiptLen];
    encode_receipt(r, b);
    const auto rf = build_mpdu(group_addr(0x5742), node_addr(0x5742, 0), link_addr(0x5742), rh, b, sizeof b);
    CHECK(g.on_frame(rf.data(), rf.size(), 11).v.kind == Verdict::Kind::Receipt);
    CHECK(g.on_frame(rf.data(), rf.size(), 12).v.drop == Drop::StaleReceipt);
    CHECK(g.peer_rung(12) == 3 && g.peer_blind(12));
  }
  // The 10 MHz mode: everything at MCS0, the RC slot too, blind or up, and from a ground that expects it before it has
  // heard the camera; its own cap.
  {
    LinkConfig a = cfg(0, 0xA1, NOW_MODE_10MHZ), b = cfg(1, 0xB1, NOW_MODE_10MHZ);
    a.psk = b.psk = Psk{1, 2, 3};
    a.ctl_nonce = 5, b.ctl_nonce = 6;
    Link cam(a), gnd(b);
    CHECK(gnd.peer_cap_kbps(1) == 0 && gnd.floor_mcs() == 0 && gnd.mode() == 0);
    int up_video = 0, blind_video = 0, rc = 0, ctl = 0;
    for (uint64_t t = 1; t < 3000; t++) {
      if (t % 25 == 0) {
        const auto ra = cam.receipt_frame(), rb = gnd.receipt_frame();
        gnd.on_frame(ra.data(), ra.size(), t);
        if (t > 1000) cam.on_frame(rb.data(), rb.size(), t);
      }
      if (t % 5 == 0) cam.push(Stream::Video, dg(t, 0, 200), t), gnd.push(Stream::Rc, dg(t, 0, 40), t), gnd.push(Stream::Control, dg(t, 0, 40), t);
      Handover h;
      while (cam.next(t, &h) == Link::Next::Frame) {
        CHECK(h.mcs == 0);
        (h.blind ? blind_video : up_video)++;
        gnd.on_frame(h.mpdu.data(), h.mpdu.size(), t);
      }
      while (gnd.next(t, &h) == Link::Next::Frame) {
        CHECK(h.mcs == 0);
        (h.stream == Stream::Rc ? rc : ctl)++;
        if (h.stream == Stream::Rc) CHECK(view_mpdu(h.mpdu.data(), h.mpdu.size())->addr1 == group_addr(0x5742));
      }
    }
    CHECK(up_video > 300 && blind_video > 150 && rc > 500 && ctl > 300);
    CHECK(cam.mode() == NOW_MODE_10MHZ && gnd.peer_mode() == NOW_MODE_10MHZ);
    CHECK(cam.cap_kbps() == 1500 && cam.statement(3000).capacity_kbps == 1500 && cam.statement(3000).mode == NOW_MODE_10MHZ);
    CHECK(gnd.peer_cap_kbps(3000) == 1500 && cam.floor_mcs() == 0 && gnd.floor_mcs() == 0 && cam.video_mcs() == 0);
    gnd.expect_mode(0);  // back at 20 MHz: the old mode's rates before the camera is heard
    CHECK(gnd.floor_mcs() == 2 && gnd.peer_cap_kbps(3000) == 0 && cam.set_mode(0) && cam.floor_mcs() == 2);
  }
  return check_done("link");
}
