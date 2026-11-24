// SPDX-License-Identifier: GPL-2.0-or-later
// The link's own transmit queues (docs/ARCHITECTURE.md §5.2, §5.5, §5.6, D13):
// one bounded FIFO per stream, strict priority control first, a deadline per
// stream. Receipts are not queued; the sender sends them on their timer ahead
// of both.
//
// - Bounds: video 4 datagrams, control 32. Video holds (D37): the reader
//   stops reading while video is full, so a radio that cannot keep up
//   backs up into the kernel socket and stalls the encoder, which drops
//   whole frames. A push to a full stream still drops its oldest datagram
//   (D5), counted in `overflow` (not `expired`, which WIRE §9 defines as the
//   deadline): for control always, for video only as a guard.
// - Deadlines (D21, D37): a video or control datagram older than 200 ms is
//   dropped at the next push, pop or age read, counted in `expired`.
// - The RC stream (D32): a queue of one, so a newer datagram replaces the
//   waiting one (counted in `overflow`), with a 20 ms deadline. It goes ahead
//   of both others; the Link paces it.
//
// Not thread-safe: the caller serialises every call.
#pragma once
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace now {

enum class Stream : uint8_t { Control = 0, Video = 1, Rc = 2 };
constexpr size_t kStreams = 3;
constexpr unsigned bit(Stream s) { return 1u << unsigned(s); }

struct Datagram {
  Stream stream = Stream::Video;
  std::vector<uint8_t> data;
  uint64_t t_ms = 0;  // when the reader queued it
};

struct QueueStats {
  uint64_t queued[kStreams] = {};    // by Stream
  uint64_t expired[kStreams] = {};   // dropped unsent at the deadline
  uint64_t overflow[kStreams] = {};  // dropped unsent: the oldest, by a push to a full stream (RC: replaced)
};

class TxQueues {
 public:
  static constexpr size_t kCap[kStreams] = {32, 4, 1};             // control, video, RC
  static constexpr int kVideoSocketQlen = 48;  // D37: the camera's video socket, ~65 ms at 8 Mbit/s
  static constexpr uint64_t kDeadlineMs[kStreams] = {200, 200, 20};  // control, video, RC
  static constexpr unsigned kAll = bit(Stream::Control) | bit(Stream::Video) | bit(Stream::Rc);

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

  // The next datagram to hand over, after dropping what has passed its
  // deadline: RC, then control, then video, among the streams in `allowed`
  // (bit(Stream)); the others wait (D29: control needs the peer's nonce; D32:
  // RC its interval too).
  std::optional<Datagram> pop(uint64_t now_ms, unsigned allowed) {
    expire(now_ms);
    for (Stream s : {Stream::Rc, Stream::Control, Stream::Video}) {
      auto& q = q_[idx(s)];
      if (q.empty() || !(allowed & bit(s))) continue;
      Datagram d = std::move(q.front());
      q.pop_front();
      return d;
    }
    return std::nullopt;
  }

  bool waiting(Stream s, uint64_t now_ms) {
    expire(now_ms);
    return !q_[idx(s)].empty();
  }
  bool empty() const { return q_[0].empty() && q_[1].empty() && q_[2].empty(); }
  bool video_empty() const { return q_[1].empty(); }
  bool video_full() const { return q_[1].size() >= kCap[1]; }  // D37: the reader holds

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
    for (size_t i = 0; i < kStreams; i++) {
      auto& q = q_[i];
      while (!q.empty() && age(now_ms, q.front().t_ms) > kDeadlineMs[i]) {
        q.pop_front();
        st_.expired[i]++;
      }
    }
  }

  std::deque<Datagram> q_[kStreams];
  QueueStats st_;
};

}  // namespace now
