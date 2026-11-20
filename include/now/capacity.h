// SPDX-License-Identifier: GPL-2.0-or-later
// The capacity figure of the statement (docs/ARCHITECTURE.md §6, WIRE §9, D7),
// as a pure state machine ticked every statement interval (100 ms).
//
// - Down: 0. Up: the cap (D14), unless the link is short.
// - Short: up, the rate loop at the floor, and the video queue has not
//   emptied for 200 ms of fresh receipts. Fresh: a receipt within 100 ms
//   (four intervals) that says the peer hears this end within that span.
//   Receipt silence or a peer that stopped hearing us is an outage, and an
//   outage never makes the link short (a gated queue backs up in one): the
//   200 ms run from the later of the queue's last empty and receipts turning
//   fresh again. While short, capacity is the frames the receipts
//   showed delivered per second (over the last second) times the mean size
//   of the video datagrams handed over in that span. Receipts count both
//   streams, so the delivered frames are scaled by video's share of the
//   frames handed over: delivered x video bytes / all frames handed over.
//   While receipts are not fresh the figure holds its last value, and the
//   window starts again when they turn fresh: silence is not a slower link.
// - Back to the cap once there has been no backlog for 2 s, so it does not
//   flap. A backlog is the entry condition's queue: not emptied for 200 ms.
//   (Literally "stayed empty for 2 s": with any video flowing the queue holds
//   each datagram for a moment, so that would never return to the cap.)
//   Link-down ends a short spell: an outage never makes the link short, and
//   it comes back up at the cap.
//
// Not thread-safe: the caller serialises every call.
#pragma once
#include <array>
#include <cstdint>

namespace now {

struct CapacityInputs {
  bool link_up = false;
  bool at_floor = false;            // the rate loop is at the floor rate
  bool receipts_fresh = false;      // see the header comment
  bool video_empty = true;          // the video queue, now
  uint64_t video_edge_ms = 0;       // when it last went empty or non-empty
  uint64_t delivered = 0;           // cumulative DATA frames the receipts showed delivered (both streams)
  uint64_t video_bytes = 0;         // cumulative video payload bytes handed over
  uint64_t frames = 0;              // cumulative DATA frames handed over (both streams)
};

class CapacityMeter {
 public:
  static constexpr uint32_t kCapKbps = 8000;      // D14
  static constexpr uint64_t kShortAfterMs = 200;  // video queue busy this long at the floor
  static constexpr uint64_t kCapAfterMs = 2000;   // no backlog this long
  static constexpr uint64_t kFreshMs = 100;       // a receipt within this: not an outage
  static constexpr uint8_t kFreshHeardAgo = 4;    // ...hearing us within as many intervals

  uint32_t tick(uint64_t now_ms, const CapacityInputs& in) {
    if (!in.receipts_fresh) stale_ = true;
    if (in.receipts_fresh && stale_) {
      stale_ = false;
      fresh_since_ms_ = now_ms;
      n_ = 0;  // the window restarts: it must not span the silence
    }
    samples_[n_++ % samples_.size()] = {now_ms, in.delivered, in.video_bytes, in.frames};
    if (!in.link_up) {
      short_ = false;
      return 0;
    }
    const uint64_t from = in.video_edge_ms > fresh_since_ms_ ? in.video_edge_ms : fresh_since_ms_;
    const bool backlog = !stale_ && !in.video_empty && now_ms >= from + kShortAfterMs;
    if (backlog) last_backlog_ms_ = now_ms;
    if (!short_ && in.at_floor && backlog) {
      short_ = true;
      held_kbps_ = kCapKbps;  // until the window has a span
    }
    if (short_ && now_ms - last_backlog_ms_ >= kCapAfterMs) short_ = false;
    if (!short_) return kCapKbps;
    if (!stale_ && n_ > 1) held_kbps_ = delivered_kbps();
    return held_kbps_;
  }

  bool is_short() const { return short_; }

 private:
  struct Sample {
    uint64_t ms = 0, delivered = 0, bytes = 0, frames = 0;
  };

  // Over the ring: the last second at one tick per 100 ms. Never above the cap.
  uint32_t delivered_kbps() const {
    const Sample& last = samples_[(n_ - 1) % samples_.size()];
    const Sample* first = n_ < samples_.size() ? &samples_[0] : &samples_[n_ % samples_.size()];
    const uint64_t span_ms = last.ms - first->ms, frames = last.frames - first->frames;
    if (span_ms == 0 || frames == 0) return 0;
    // delivered x (video bytes per frame handed over, either stream) x 8 / ms = kbit/s
    const uint64_t kbps = (last.delivered - first->delivered) * (last.bytes - first->bytes) * 8 / frames / span_ms;
    return uint32_t(kbps > kCapKbps ? kCapKbps : kbps);
  }

  std::array<Sample, 11> samples_{};  // 11 ticks at 100 ms: 1 s of span
  uint32_t n_ = 0;
  bool short_ = false;
  uint64_t last_backlog_ms_ = 0;
  uint32_t held_kbps_ = kCapKbps;
  bool stale_ = true;            // receipts not fresh (start: none yet)
  uint64_t fresh_since_ms_ = 0;  // when they last turned fresh
};

}  // namespace now
