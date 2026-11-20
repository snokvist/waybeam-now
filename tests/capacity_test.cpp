// SPDX-License-Identifier: GPL-2.0-or-later
// ARCHITECTURE §6 capacity figure: cap, down, short (entry, figure, exit),
// and that an outage never makes the link short.
#include "check.h"
#include "now/capacity.h"

using namespace now;

namespace {

// A link at the floor whose video queue went busy at `busy_from` and stays
// busy; delivering `fps` frames a second of `bytes` each, ticked every 100 ms.
struct Feed {
  CapacityInputs in;
  uint64_t t = 0;
  uint32_t last = 0;
  Feed() {
    in.link_up = true;
    in.at_floor = true;
    in.receipts_fresh = true;
  }
  uint32_t tick(uint32_t fps = 0, uint32_t bytes = 1000) {
    t += 100;
    in.delivered += fps / 10;
    in.frames += fps / 10;
    in.video_bytes += uint64_t(fps / 10) * bytes;
    return last = meter.tick(t, in);
  }
  void busy() {
    in.video_empty = false;
    in.video_edge_ms = t;
  }
  void empty() {
    in.video_empty = true;
    in.video_edge_ms = t;
  }
  CapacityMeter meter;
};

}  // namespace

int main() {
  // Up and healthy: the cap. Down: 0.
  {
    Feed f;
    CHECK(f.tick(500) == 8000 && !f.meter.is_short());
    f.in.link_up = false;
    CHECK(f.tick() == 0);
  }
  // Busy at the floor: short after 200 ms, not at 100 ms; the figure is the
  // delivered rate times the mean video size: 600 fps x 1000 B = 4800 kbit/s.
  {
    Feed f;
    f.tick(600);
    f.busy();
    CHECK(f.tick(600) == 8000);  // 100 ms busy
    CHECK(f.tick(600) == 4800 && f.meter.is_short());  // 200 ms
    for (int i = 0; i < 15; i++) f.tick(600);
    CHECK(f.last == 4800);  // over the 1 s window
    for (int i = 0; i < 12; i++) f.tick(300, 1200);  // falls: 300 x 1200 B
    CHECK(f.last == 2880);
    // Stays short until there has been no backlog for 2 s.
    f.empty();
    for (int i = 0; i < 19; i++) f.tick(300, 1200);
    CHECK(f.meter.is_short());
    CHECK(f.tick(300, 1200) == 8000 && !f.meter.is_short());
  }
  // A brief empty, then busy again, does not end the spell.
  {
    Feed f;
    f.tick(600);
    f.busy();
    f.tick(600);
    f.tick(600);
    CHECK(f.meter.is_short());
    f.empty();
    for (int i = 0; i < 10; i++) f.tick(600);
    f.busy();
    for (int i = 0; i < 15; i++) f.tick(600);
    CHECK(f.meter.is_short());
  }
  // Busy but above the floor: not short (the loop has margin left).
  {
    Feed f;
    f.in.at_floor = false;
    f.tick(600);
    f.busy();
    for (int i = 0; i < 10; i++) CHECK(f.tick(600) == 8000);
  }
  // An outage: down (0), then up with the queue busy from before. Down
  // ended any short spell, and the link comes back at the cap until 200 ms
  // of fresh busy time at the floor.
  {
    Feed f;
    f.tick(600);
    f.busy();
    f.tick(600);
    f.tick(600);
    CHECK(f.meter.is_short());
    f.in.link_up = false;
    CHECK(f.tick() == 0 && !f.meter.is_short());
    f.in.link_up = true;
    f.empty();  // link-down flushed the video queue
    CHECK(f.tick(600) == 8000);
    f.busy();
    CHECK(f.tick(600) == 8000);
    CHECK(f.tick(600) != 8000 && f.meter.is_short());
  }
  // The window is one second: five ticks after 600/s falls to 300/s the
  // figure is midway (450/s x 1000 B = 3600), not yet 2400.
  {
    Feed f;
    f.tick(600);
    f.busy();
    for (int i = 0; i < 15; i++) f.tick(600);
    for (int i = 0; i < 5; i++) f.tick(300);
    CHECK(f.last == 3600);
  }
  // Receipt silence during a short spell: the figure holds; when receipts
  // turn fresh the window starts again instead of averaging the silence in.
  {
    Feed f;
    f.tick(600);
    f.busy();
    for (int i = 0; i < 15; i++) f.tick(600);
    CHECK(f.last == 4800);
    f.in.receipts_fresh = false;
    for (int i = 0; i < 6; i++) CHECK(f.tick(0) == 4800);
    f.in.receipts_fresh = true;
    CHECK(f.tick(600) == 4800);  // one sample: no span yet, held
    CHECK(f.tick(600) == 4800);  // one span, all at 600/s
  }
  // Control in the delivered count is scaled out: 600 frames/s delivered of
  // which 200 are 50-byte control frames (video 400 x 1000 B = 3200).
  {
    Feed f;
    f.tick(600);
    f.busy();
    for (int i = 0; i < 12; i++) {
      f.t += 100;
      f.in.delivered += 60;
      f.in.frames += 60;
      f.in.video_bytes += 40 * 1000;  // control bytes are not video bytes
      f.last = f.meter.tick(f.t, f.in);
    }
    CHECK(f.last == 3200);
  }
  // Short but delivering more than the cap (a burst draining): the cap.
  {
    Feed f;
    f.tick(1200);
    f.busy();
    f.tick(1200);
    CHECK(f.tick(1200) == 8000 && f.meter.is_short());  // 1200 x 1000 B = 9600
  }
  // Receipt silence (an outage still inside the link-up second): a queue
  // backed up behind the in-flight bound is not a short link. When receipts
  // turn fresh again, the 200 ms start over.
  {
    Feed f;
    f.tick(600);
    f.busy();
    f.in.receipts_fresh = false;
    for (int i = 0; i < 9; i++) CHECK(f.tick() == 8000 && !f.meter.is_short());
    f.in.receipts_fresh = true;
    CHECK(f.tick(600) == 8000);  // fresh again, queue still busy: 0 ms
    CHECK(f.tick(600) == 8000);  // 100 ms
    CHECK(f.tick(600) != 8000 && f.meter.is_short());  // 200 ms
  }
  // Short with nothing handed over in the window: 0, not a division by zero.
  {
    Feed f;
    f.tick(600);
    f.busy();
    f.tick(600);
    f.tick(600);
    for (int i = 0; i < 12; i++) f.tick(0);
    CHECK(f.last == 0 && f.meter.is_short());
  }
  return check_done("capacity");
}
