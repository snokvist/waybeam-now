// SPDX-License-Identifier: GPL-2.0-or-later
// ARCHITECTURE §5.2 / §5.5 / §5.6 stream queues: priority, deadlines, bounds,
// the link-down flush.
#include "check.h"
#include "now/queue.h"

using namespace now;

static std::vector<uint8_t> dg(uint8_t tag) { return std::vector<uint8_t>(10, tag); }

int main() {
  // Control goes first; within a stream, FIFO.
  {
    TxQueues q;
    q.push(Stream::Video, dg(1), 0);
    q.push(Stream::Video, dg(2), 0);
    q.push(Stream::Control, dg(3), 0);
    auto a = q.pop(1), b = q.pop(1), c = q.pop(1);
    CHECK(a && a->stream == Stream::Control && a->data[0] == 3);
    CHECK(b && b->data[0] == 1 && c && c->data[0] == 2);
    CHECK(!q.pop(1) && q.empty());
  }
  // Deadlines: video 60 ms, control 200 ms; at the deadline still sent, past
  // it dropped and counted.
  {
    TxQueues q;
    q.push(Stream::Video, dg(1), 100);
    q.push(Stream::Control, dg(2), 100);
    CHECK(q.video_age_ms(160) == 60);
    CHECK(q.video_age_ms(161) == 0 && q.stats().expired[1] == 1);
    CHECK(q.pop(300) && q.stats().expired[0] == 0);  // control at 200 ms: still goes
    q.push(Stream::Control, dg(3), 100);
    CHECK(!q.pop(301) && q.stats().expired[0] == 1);
    CHECK(q.stats().expired[0] + q.stats().expired[1] == 2);
  }
  // Bounds: a full stream refuses the push and keeps what it has; the
  // other stream is not affected.
  {
    TxQueues q;
    for (int i = 0; i < 128; i++) CHECK(q.push(Stream::Video, dg(uint8_t(i)), 0));
    CHECK(q.full(Stream::Video, 0) && !q.push(Stream::Video, dg(200), 0));
    CHECK(q.stats().queued[1] == 128 && !q.full(Stream::Control, 0));
    for (int i = 0; i < 32; i++) CHECK(q.push(Stream::Control, dg(uint8_t(i)), 0));
    CHECK(q.full(Stream::Control, 0) && !q.push(Stream::Control, dg(9), 0));
    auto c = q.pop(0);
    CHECK(c && c->stream == Stream::Control && !q.full(Stream::Control, 0));
    for (int i = 0; i < 31; i++) q.pop(0);
    auto a = q.pop(0);
    CHECK(a && a->stream == Stream::Video && a->data[0] == 0 && !q.full(Stream::Video, 0));
    CHECK(q.stats().expired[0] + q.stats().expired[1] == 0);
  }
  // Handover stopped (nothing pops): entries past their deadline expire, so
  // a steady stream is never held by stale ones, only a real burst holds.
  {
    TxQueues q;
    int refused = 0;
    for (int i = 0; i < 1000; i++) refused += !q.push(Stream::Video, dg(1), uint64_t(i) * 2);  // 500/s for 2 s
    CHECK(refused == 0 && q.stats().expired[1] > 900);
    CHECK(!q.full(Stream::Video, 2000));
  }
  // The video queue's empty/non-empty edge moves on every path that changes
  // it: push, pop, expiry, flush; not on control, not without a change.
  {
    TxQueues q;
    CHECK(q.video_edge_ms() == 0);
    q.push(Stream::Control, dg(1), 5);
    CHECK(q.video_edge_ms() == 0);
    q.push(Stream::Video, dg(1), 10);
    CHECK(q.video_edge_ms() == 10);
    q.push(Stream::Video, dg(1), 12);
    CHECK(q.video_edge_ms() == 10);  // still non-empty: no edge
    q.pop(20);  // control
    q.pop(21);
    CHECK(q.video_edge_ms() == 10);
    q.pop(22);
    CHECK(q.video_edge_ms() == 22);  // popped empty
    q.push(Stream::Video, dg(1), 30);
    CHECK(q.video_edge_ms() == 30);
    CHECK(q.video_age_ms(100) == 0 && q.video_edge_ms() == 100);  // expired empty
    q.push(Stream::Video, dg(1), 110);
    q.flush_video(120);
    CHECK(q.video_edge_ms() == 120);  // flushed empty
  }
  // Link down: the video queue goes to `expired`; control stays.
  {
    TxQueues q;
    for (int i = 0; i < 5; i++) q.push(Stream::Video, dg(1), 0);
    q.push(Stream::Control, dg(2), 0);
    q.flush_video(0);
    CHECK(q.video_empty() && q.stats().expired[1] == 5 && !q.empty());
    CHECK(q.video_age_ms(10) == 0);
  }
  // A clock read before the push (another thread) is age 0, not a wrap.
  {
    TxQueues q;
    q.push(Stream::Video, dg(1), 100);
    CHECK(q.video_age_ms(99) == 0 && q.pop(99));
  }
  return check_done("queue");
}
