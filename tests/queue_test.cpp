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
  // video_ok false holds video, not control.
  {
    TxQueues q;
    q.push(Stream::Video, dg(1), 0);
    q.push(Stream::Control, dg(2), 0);
    auto a = q.pop(0, false);
    CHECK(a && a->stream == Stream::Control);
    CHECK(!q.pop(0, false) && !q.video_empty());
    CHECK(q.pop(0) && q.video_empty());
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
    CHECK(q.expired_total() == 2);
  }
  // Bounds: a full queue drops its oldest, counted as overflow, not expired.
  {
    TxQueues q;
    for (int i = 0; i < 130; i++) q.push(Stream::Video, dg(uint8_t(i)), 0);
    CHECK(q.stats().overflow[1] == 2 && q.stats().queued[1] == 130);
    auto a = q.pop(0);
    CHECK(a && a->data[0] == 2);  // 0 and 1 were dropped
    for (int i = 0; i < 33; i++) q.push(Stream::Control, dg(uint8_t(i)), 0);
    CHECK(q.stats().overflow[0] == 1 && q.expired_total() == 0);
  }
  // Handover stopped (nothing pops): entries past their deadline expire on
  // push, so a steady stream never overflows, only a real burst does.
  {
    TxQueues q;
    for (int i = 0; i < 1000; i++) q.push(Stream::Video, dg(1), uint64_t(i) * 2);  // 500/s for 2 s
    CHECK(q.stats().overflow[1] == 0 && q.stats().expired[1] > 900);
  }
  // Link down: the video queue goes to `expired`; control stays.
  {
    TxQueues q;
    for (int i = 0; i < 5; i++) q.push(Stream::Video, dg(1), 0);
    q.push(Stream::Control, dg(2), 0);
    q.flush_video();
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
