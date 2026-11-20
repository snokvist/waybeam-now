// SPDX-License-Identifier: GPL-2.0-or-later
// The link's own transmit queues (docs/ARCHITECTURE.md §5.2, §5.5, §5.6, D13):
// one bounded FIFO per stream, strict priority control first, a deadline per
// stream. Receipts are not queued; the sender sends them on their timer ahead
// of both.
//
// - Bounds: video 128 datagrams, control 32. A full stream is held, not
//   dropped: the reader stops reading that stream's socket until there is
//   room, so the application's next send waits in the kernel (backpressure
//   inside the link is allowed; D5 rules it out only as the feedback to the
//   encoder, which is the capacity statement). The other stream is not held.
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
  uint64_t queued[2] = {};   // by Stream
  uint64_t expired[2] = {};  // deadline or link-down flush
};

class TxQueues {
 public:
  static constexpr size_t kCap[2] = {32, 128};          // control, video
  static constexpr uint64_t kDeadlineMs[2] = {200, 60};  // control, video

  // Is stream `s` at its bound, after expiry? The reader holds it while so.
  // Expiry first: while DATA handover is stopped nothing pops, and a stream
  // must not be held by entries already past their deadline.
  bool full(Stream s, uint64_t now_ms) {
    expire(now_ms);
    return q_[idx(s)].size() >= kCap[idx(s)];
  }

  // False, and nothing queued, if the stream is full: check full() first.
  bool push(Stream s, std::vector<uint8_t> data, uint64_t now_ms) {
    if (full(s, now_ms)) return false;
    q_[idx(s)].push_back(Datagram{s, std::move(data), now_ms});
    st_.queued[idx(s)]++;
    note_video(now_ms);
    return true;
  }

  // The next datagram to hand over, control first, after dropping what has
  // passed its deadline.
  std::optional<Datagram> pop(uint64_t now_ms) {
    expire(now_ms);
    for (Stream s : {Stream::Control, Stream::Video}) {
      auto& q = q_[idx(s)];
      if (q.empty()) continue;
      Datagram d = std::move(q.front());
      q.pop_front();
      note_video(now_ms);
      return d;
    }
    return std::nullopt;
  }

  bool empty() const { return q_[0].empty() && q_[1].empty(); }
  bool video_empty() const { return q_[1].empty(); }

  // §5.5: link down. The video queue is flushed into `expired`.
  void flush_video(uint64_t now_ms) {
    st_.expired[1] += q_[1].size();
    q_[1].clear();
    note_video(now_ms);
  }

  // §6: when the video queue last went empty or non-empty (0: never).
  uint64_t video_edge_ms() const { return video_edge_ms_; }

  // §6 queue_ms: the age of the oldest video datagram, after expiry.
  uint32_t video_age_ms(uint64_t now_ms) {
    expire(now_ms);
    if (q_[1].empty()) return 0;
    return uint32_t(age(now_ms, q_[1].front().t_ms));
  }

  const QueueStats& stats() const { return st_; }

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
    note_video(now_ms);
  }

  void note_video(uint64_t now_ms) {
    if (q_[1].empty() != video_was_empty_) {
      video_was_empty_ = !video_was_empty_;
      video_edge_ms_ = now_ms;
    }
  }

  std::deque<Datagram> q_[2];
  QueueStats st_;
  bool video_was_empty_ = true;
  uint64_t video_edge_ms_ = 0;
};

}  // namespace now
