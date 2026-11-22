// SPDX-License-Identifier: GPL-2.0-or-later
// ARCHITECTURE §5.2 / §5.5 / §5.6 stream queues: priority, deadlines (D21),
// drop-oldest bounds (D5).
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
    auto a = q.pop(1, true), b = q.pop(1, true), c = q.pop(1, true);
    CHECK(a && a->stream == Stream::Control && a->data[0] == 3);
    CHECK(b && b->data[0] == 1 && c && c->data[0] == 2);
    CHECK(!q.pop(1, true) && q.empty());
  }
  // Deadlines: video 20 ms, control 200 ms; at the deadline still sent, past
  // it dropped and counted.
  {
    TxQueues q;
    q.push(Stream::Video, dg(1), 100);
    q.push(Stream::Control, dg(2), 100);
    CHECK(q.video_age_ms(120) == 20);
    CHECK(q.video_age_ms(121) == 0 && q.stats().expired[1] == 1);
    CHECK(q.pop(300, true) && q.stats().expired[0] == 0);  // control at 200 ms: still goes
    q.push(Stream::Control, dg(3), 100);
    CHECK(!q.pop(301, true) && q.stats().expired[0] == 1);
    CHECK(q.stats().expired[0] + q.stats().expired[1] == 2);
  }
  // Bounds: a push to a full stream drops its oldest, counted in overflow
  // (not expired); the other stream is not affected.
  {
    TxQueues q;
    for (int i = 0; i < 128; i++) q.push(Stream::Video, dg(uint8_t(i)), 0);
    CHECK(q.stats().expired[1] == 0);
    q.push(Stream::Video, dg(200), 0);
    CHECK(q.stats().expired[1] == 0 && q.stats().overflow[1] == 1 && q.stats().queued[1] == 129);
    for (int i = 0; i < 33; i++) q.push(Stream::Control, dg(uint8_t(i)), 0);
    CHECK(q.stats().overflow[0] == 1 && q.stats().overflow[1] == 1);
    auto c = q.pop(0, true);
    CHECK(c && c->stream == Stream::Control && c->data[0] == 1);  // 0 was dropped
    for (int i = 0; i < 31; i++) q.pop(0, true);
    auto a = q.pop(0, true);
    CHECK(a && a->stream == Stream::Video && a->data[0] == 1);  // 0 was dropped
    for (int i = 0; i < 126; i++) q.pop(0, true);
    auto last = q.pop(0, true);
    CHECK(last && last->data[0] == 200 && !q.pop(0, true));  // the newest stays
  }
  // Nothing popping (link down or a blocked send): entries past their
  // deadline expire, so the queue never fills with stale ones.
  {
    TxQueues q;
    for (int i = 0; i < 1000; i++) q.push(Stream::Video, dg(1), uint64_t(i) * 2);  // 500/s for 2 s
    CHECK(q.stats().expired[1] > 980 && q.stats().overflow[1] == 0);
  }
  // A clock read before the push (another thread) is age 0, not a wrap.
  {
    TxQueues q;
    q.push(Stream::Video, dg(1), 100);
    CHECK(q.video_age_ms(99) == 0 && q.pop(99, true));
  }
  // The RC slot (D32): newest wins, the replaced one counted; 20 ms deadline;
  // independent of the two streams.
  {
    TxQueues q;
    q.push(Stream::Control, dg(9), 0);
    q.push_rc(dg(1), 0);
    q.push_rc(dg(2), 1);
    CHECK(q.stats().rc_queued == 2 && q.stats().rc_replaced == 1 && q.rc_waiting(1));
    auto r = q.pop_rc(1);
    CHECK(r && r->data[0] == 2 && !q.rc_waiting(1) && !q.pop_rc(1));
    auto c = q.pop(1, true);
    CHECK(c && c->stream == Stream::Control && c->data[0] == 9);  // the control FIFO untouched
    q.push_rc(dg(3), 10);
    CHECK(q.rc_waiting(30) && !q.rc_waiting(31) && q.stats().rc_expired == 1);
    CHECK(!q.pop_rc(31));
  }
  return check_done("queue");
}
