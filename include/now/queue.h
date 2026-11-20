// SPDX-License-Identifier: GPL-2.0-or-later
// The link's own transmit queues (docs/ARCHITECTURE.md §5.2, §5.5, §5.6, D13):
// one bounded FIFO per stream, strict priority control first, a deadline per
// stream. Receipts are not queued; the sender sends them on their timer ahead
// of both.
//
// - Bounds: video 128 datagrams, control 32. The reader thread must never
//   wait on the link (D5), so a push to a full queue drops the OLDEST entry
//   (the one nearest its deadline) and counts it in `overflow`.
// - Deadlines: a video datagram older than 60 ms, a control one older than
//   200 ms, is dropped at the next push, pop or age read, counted in `expired`.
// - Link down flushes the video queue into `expired` (§5.5), so the link comes
//   back with fresh video.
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
  uint64_t expired[2] = {};   // deadline or link-down flush
  uint64_t overflow[2] = {};  // pushed onto a full queue: the oldest dropped
};

class TxQueues {
 public:
  static constexpr size_t kCap[2] = {32, 128};          // control, video
  static constexpr uint64_t kDeadlineMs[2] = {200, 60};  // control, video

  // Expires first: while DATA handover is stopped nothing pops, and the
  // queue must not fill with entries already past their deadline.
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
  // passed its deadline. `video_ok` false (the rate loop or a gate holds
  // video back) leaves video queued; control still goes.
  std::optional<Datagram> pop(uint64_t now_ms, bool video_ok = true) {
    expire(now_ms);
    for (Stream s : {Stream::Control, Stream::Video}) {
      auto& q = q_[idx(s)];
      if (q.empty() || (s == Stream::Video && !video_ok)) continue;
      Datagram d = std::move(q.front());
      q.pop_front();
      return d;
    }
    return std::nullopt;
  }

  bool empty() const { return q_[0].empty() && q_[1].empty(); }
  bool video_empty() const { return q_[1].empty(); }

  // §5.5: link down. The video queue is flushed into `expired`.
  void flush_video() {
    st_.expired[1] += q_[1].size();
    q_[1].clear();
  }

  // §6 queue_ms: the age of the oldest video datagram, after expiry.
  uint32_t video_age_ms(uint64_t now_ms) {
    expire(now_ms);
    if (q_[1].empty()) return 0;
    return uint32_t(age(now_ms, q_[1].front().t_ms));
  }

  const QueueStats& stats() const { return st_; }
  uint64_t expired_total() const { return st_.expired[0] + st_.expired[1]; }

 private:
  static size_t idx(Stream s) { return size_t(s); }
  static uint64_t age(uint64_t now, uint64_t then) { return now > then ? now - then : 0; }

  void expire(uint64_t now_ms) {
    for (size_t i = 0; i < 2; i++) {
      auto& q = q_[i];
      while (!q.empty() && age(now_ms, q.front().t_ms) > kDeadlineMs[i]) {
        q.pop_front();
        st_.expired[i]++;
      }
    }
  }

  std::deque<Datagram> q_[2];
  QueueStats st_;
};

}  // namespace now
