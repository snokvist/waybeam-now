// SPDX-License-Identifier: GPL-2.0-or-later
// The link's own transmit queues (docs/ARCHITECTURE.md §5.2, §5.5, §5.6, D13):
// one bounded FIFO per stream, strict priority control first, a deadline per
// stream. Receipts are not queued; the sender sends them on their timer ahead
// of both.
//
// - Bounds: video 128 datagrams, control 32. A push to a full stream drops
//   its oldest datagram (D5, operator 2026-11-20), counted in `overflow`
//   (not `expired`, which WIRE §9 defines as the deadline), so the
//   reader never stops reading and no age hides in the kernel socket queue.
// - Deadlines (D21): a video datagram older than 20 ms, a control one older
//   than 200 ms, is dropped at the next push, pop or age read, counted in
//   `expired`.
// - The RC slot (D32): one datagram, newest wins (the one it replaces is
//   counted), dropped after 20 ms. It goes ahead of both streams; the Link
//   paces it.
//
// Not thread-safe: the caller serialises every call.
#pragma once
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace now {

enum class Stream : uint8_t { Control = 0, Video = 1 };

struct Datagram {
  Stream stream = Stream::Video;
  std::vector<uint8_t> data;
  uint64_t t_ms = 0;  // when the reader queued it
};

struct QueueStats {
  uint64_t queued[2] = {};    // by Stream
  uint64_t expired[2] = {};   // dropped unsent at the deadline
  uint64_t overflow[2] = {};  // dropped unsent: the oldest, by a push to a full stream
  uint64_t rc_queued = 0, rc_replaced = 0, rc_expired = 0;  // the RC slot
};

class TxQueues {
 public:
  static constexpr size_t kCap[2] = {32, 128};          // control, video
  static constexpr uint64_t kDeadlineMs[2] = {200, 20};  // control, video
  static constexpr uint64_t kRcDeadlineMs = 20;

  // Into the RC slot: replaces a datagram still waiting there.
  void push_rc(std::vector<uint8_t> data, uint64_t now_ms) {
    expire(now_ms);
    st_.rc_replaced += rc_full_;
    rc_.data = std::move(data);
    rc_.t_ms = now_ms;
    rc_full_ = true;
    st_.rc_queued++;
  }
  // The RC slot's datagram, if one is waiting and in time.
  std::optional<Datagram> pop_rc(uint64_t now_ms) {
    expire(now_ms);
    if (!rc_full_) return std::nullopt;
    rc_full_ = false;
    return Datagram{Stream::Control, std::move(rc_.data), rc_.t_ms};
  }
  bool rc_waiting(uint64_t now_ms) {
    expire(now_ms);
    return rc_full_;
  }

  // Queues the datagram, after expiry; a full stream drops its oldest first.
  void push(Stream s, std::vector<uint8_t> data, uint64_t now_ms) {
    expire(now_ms);
    auto& q = q_[idx(s)];
    if (q.size() >= kCap[idx(s)]) {
      q.pop_front();
      st_.overflow[idx(s)]++;
    }
    q.push_back(Datagram{s, std::move(data), now_ms});
    st_.queued[idx(s)]++;
  }

  // The next datagram to hand over, control first, after dropping what has
  // passed its deadline. `control_ok` false: control waits (D29: no peer
  // nonce yet) and only video is handed over.
  std::optional<Datagram> pop(uint64_t now_ms, bool control_ok) {
    expire(now_ms);
    for (Stream s : {Stream::Control, Stream::Video}) {
      auto& q = q_[idx(s)];
      if (q.empty() || (s == Stream::Control && !control_ok)) continue;
      Datagram d = std::move(q.front());
      q.pop_front();
      return d;
    }
    return std::nullopt;
  }

  bool empty() const { return q_[0].empty() && q_[1].empty(); }
  bool video_empty() const { return q_[1].empty(); }

  // §6 queue_ms: the age of the oldest video datagram, after expiry.
  uint32_t video_age_ms(uint64_t now_ms) {
    expire(now_ms);
    if (q_[1].empty()) return 0;
    return uint32_t(age(now_ms, q_[1].front().t_ms));
  }

  const QueueStats& stats() const { return st_; }

  static uint64_t age(uint64_t now, uint64_t then) { return now > then ? now - then : 0; }

 private:
  static size_t idx(Stream s) { return size_t(s); }

  void expire(uint64_t now_ms) {
    for (size_t i = 0; i < 2; i++) {
      auto& q = q_[i];
      while (!q.empty() && age(now_ms, q.front().t_ms) > kDeadlineMs[i]) {
        q.pop_front();
        st_.expired[i]++;
      }
    }
    if (rc_full_ && age(now_ms, rc_.t_ms) > kRcDeadlineMs) {
      rc_full_ = false;
      st_.rc_expired++;
    }
  }

  std::deque<Datagram> q_[2];
  Datagram rc_;  // the RC slot, while rc_full_
  bool rc_full_ = false;
  QueueStats st_;
};

}  // namespace now
