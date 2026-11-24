// SPDX-License-Identifier: GPL-2.0-or-later
// ARCHITECTURE §5.2 / §5.5 / §5.6 stream queues: priority, deadlines (D21),
// drop-oldest bounds (D5), the video hold (D37).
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
    auto a = q.pop(1, TxQueues::kAll), b = q.pop(1, TxQueues::kAll), c = q.pop(1, TxQueues::kAll);
    CHECK(a && a->stream == Stream::Control && a->data[0] == 3);
    CHECK(b && b->data[0] == 1 && c && c->data[0] == 2);
    CHECK(!q.pop(1, TxQueues::kAll) && q.empty());
  }
  // Deadlines: video and control 200 ms; at the deadline still sent, past it
  // dropped and counted.
  {
    TxQueues q;
    q.push(Stream::Video, dg(1), 100);
    CHECK(q.video_age_ms(300) == 200);
    CHECK(q.video_age_ms(301) == 0 && q.stats().expired[1] == 1);
    q.push(Stream::Control, dg(2), 400);
    CHECK(q.pop(600, TxQueues::kAll) && q.stats().expired[0] == 0);  // control at 200 ms: still goes
    q.push(Stream::Control, dg(3), 400);
    CHECK(!q.pop(601, TxQueues::kAll) && q.stats().expired[0] == 1);
    CHECK(q.stats().expired[0] + q.stats().expired[1] == 2);
  }
  // Video holds at 4 (D37): full is what stops the reader. A push past it
  // still drops the oldest, as a guard, counted in overflow (not expired);
  // control drops its oldest at 32 (D5); neither affects the other.
  {
    TxQueues q;
    for (int i = 0; i < 3; i++) q.push(Stream::Video, dg(uint8_t(i)), 0);
    CHECK(!q.video_full());
    q.push(Stream::Video, dg(3), 0);
    CHECK(q.video_full() && q.stats().overflow[1] == 0);
    q.push(Stream::Video, dg(200), 0);
    CHECK(q.stats().expired[1] == 0 && q.stats().overflow[1] == 1 && q.stats().queued[1] == 5);
    for (int i = 0; i < 33; i++) q.push(Stream::Control, dg(uint8_t(i)), 0);
    CHECK(q.stats().overflow[0] == 1 && q.stats().overflow[1] == 1);
    auto c = q.pop(0, TxQueues::kAll);
    CHECK(c && c->stream == Stream::Control && c->data[0] == 1);  // 0 was dropped
    for (int i = 0; i < 31; i++) q.pop(0, TxQueues::kAll);
    auto a = q.pop(0, TxQueues::kAll);
    CHECK(a && a->stream == Stream::Video && a->data[0] == 1 && !q.video_full());  // 0 was dropped
    for (int i = 0; i < 2; i++) q.pop(0, TxQueues::kAll);
    auto last = q.pop(0, TxQueues::kAll);
    CHECK(last && last->data[0] == 200 && !q.pop(0, TxQueues::kAll));  // the newest stays
  }
  // Nothing popping (link down or a blocked send): a held queue goes stale
  // and expires at the next age read, so the reader reads again.
  {
    TxQueues q;
    for (int i = 0; i < 4; i++) q.push(Stream::Video, dg(1), 0);
    CHECK(q.video_full() && q.video_age_ms(200) == 200);
    CHECK(q.video_age_ms(201) == 0 && q.stats().expired[1] == 4 && !q.video_full());
  }
  // A clock read before the push (another thread) is age 0, not a wrap.
  {
    TxQueues q;
    q.push(Stream::Video, dg(1), 100);
    CHECK(q.video_age_ms(99) == 0 && q.pop(99, TxQueues::kAll));
  }
  // The RC stream (D32): a queue of one, so newest wins (the replaced one is
  // counted as overflow); 20 ms deadline; first in line, unless held back.
  {
    TxQueues q;
    q.push(Stream::Control, dg(9), 0);
    q.push(Stream::Rc, dg(1), 0);
    q.push(Stream::Rc, dg(2), 1);
    CHECK(q.stats().queued[2] == 2 && q.stats().overflow[2] == 1 && q.waiting(Stream::Rc, 1));
    auto held = q.pop(1, TxQueues::kAll & ~bit(Stream::Rc));  // RC held back: control goes
    CHECK(held && held->stream == Stream::Control && held->data[0] == 9);
    auto r = q.pop(1, TxQueues::kAll);
    CHECK(r && r->stream == Stream::Rc && r->data[0] == 2 && !q.waiting(Stream::Rc, 1) && !q.pop(1, TxQueues::kAll));
    q.push(Stream::Rc, dg(3), 10);
    CHECK(q.waiting(Stream::Rc, 30) && !q.waiting(Stream::Rc, 31) && q.stats().expired[2] == 1);
    CHECK(!q.pop(31, TxQueues::kAll));
  }
  return check_done("queue");
}
