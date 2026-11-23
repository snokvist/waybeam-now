// SPDX-License-Identifier: GPL-2.0-or-later
// The ground's venc FEC filter (protocols/venc-fec.md, ARCHITECTURE D3): sits
// between the receiver and --video-out and forwards source RTP only.
//
// - A datagram that is not RTP, or not the stream its parity names (by SSRC),
//   passes at once and untouched; so does every packet of a frame when none of
//   the last kFecArmFrames frames carried parity ("unarmed"), gap or not. A
//   stream without parity is therefore forwarded byte-identically. The window
//   lets a producer skip parity on a small frame (r = 0) without disarming the
//   next.
// - Armed: in-order packets pass at once
//   and a copy is kept for the frame's blocks; after a gap, later packets wait.
//   A block holding k of its k + r symbols is rebuilt and released in order.
//   A frame without parity cannot be told from one whose parity is still to
//   come, so a gap in it, or a lost last packet, holds what follows until the
//   next frame's parity or the frame after it: at most about one frame.
// - L (parity byte 13): the frame's last parity datagram. Its frame's gaps
//   are final at it, not at the next frame's first datagram (a frame
//   interval later; nearly every frame is one block, so nearly every failed
//   block). A lost L, or a producer without it, falls back to that. With an
//   ear, L waits for the ACKing adapter to reach it (hold_l).
// - Give up by order: the link never reorders, so parity of a later block, or
//   a datagram of a later frame, means an earlier gap is final. A ground with
//   an ear (two receiving adapters) can reorder by their USB skew: a late
//   datagram of an earlier frame is then ignored (armed) or passed (unarmed),
//   never ending the current frame, and a source already released is dropped. Release what
//   arrived, in order, with the gap. Backstops: kFecStallUs with nothing new,
//   and kFecHoldBytes held.
// - Parity is never forwarded. A new parity SSRC (a venc restart) flushes and
//   starts over; so does kFecResyncUs of silence, after which the 16-bit seq
//   can no longer be extended from the last one.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <vector>

#include "now/wire.h"

namespace now {

inline constexpr uint8_t kFecPt = 100;
inline constexpr uint8_t kFecLast = 0x10;  // L, parity byte 13: the frame's last parity datagram
inline constexpr uint32_t kFecSsrcXor = 0x52534643;   // parity SSRC = media SSRC ^ this
inline constexpr uint64_t kFecStallUs = 50000;
inline constexpr uint64_t kFecResyncUs = 1000000;
inline constexpr unsigned kFecArmFrames = 8;  // frames without parity before disarming
inline constexpr size_t kFecHoldBytes = 256 * kMaxPayload;  // waiting datagrams, at least 256 (the frame's copies kept
                                                      // for decoding are bounded by the frame itself)

class FecFilter {
 public:
  using Emit = std::function<void(const uint8_t*, size_t)>;
  explicit FecFilter(Emit emit) : emit_(std::move(emit)) {}

  void push(const uint8_t* d, size_t n, uint64_t now_us, uint32_t counter = 0);  // counter: the link frame's
  void tick(uint64_t now_us);             // the stall backstop
  uint64_t due_us(uint64_t now_us) const;  // until tick() is needed; UINT64_MAX when nothing waits
  // With an ear (proposed D35), L waits for the ACKing adapter, whose retries
  // can still fill a gap the ear's copy of L would close: l_waiting() is the
  // L's counter, and the caller closes once that adapter has reached it. A
  // new frame closes anyway.
  bool hold_l = false;
  uint32_t l_waiting() const { return l_wait_ ? l_counter_ : 0; }
  void close_at_l();

  uint64_t recovered = 0;      // source packets rebuilt from parity
  uint64_t parity_pkts = 0;    // parity datagrams received
  uint64_t failed_blocks = 0;  // releases that skipped a lost packet
  uint64_t late_dropped = 0;   // sources come after their frame or block was released (two adapters reorder)

 private:
  void parity(const uint8_t* d, size_t n, uint64_t now_us, uint32_t counter);
  void new_frame(uint32_t ts);
  void resync(uint16_t seq, uint32_t ts, uint64_t now_us);
  bool earlier(uint32_t ts) const { return int32_t(ts - ts_) < 0; }  // than the current frame
  void end_frame();
  void try_decode();
  void drain(uint64_t now_us);
  void give_up(uint32_t end);
  uint32_t ext(uint16_t seq) const;
  void release(const std::vector<uint8_t>& p);
  uint32_t end_all() const;

  Emit emit_;
  bool armed() const { return since_parity_ < kFecArmFrames; }

  bool have_ssrc_ = false, frame_parity_ = false, l_wait_ = false;
  unsigned since_parity_ = kFecArmFrames;  // frames ended without parity since the last with
  uint32_t ssrc_ = 0, ts_ = 0, next_ = 0, l_counter_ = 0;  // next_: the next source to forward (extended seq)
  uint8_t pt_ = 96;
  std::map<uint32_t, std::vector<uint8_t>> pkts_;  // the current frame's sources, by extended seq
  size_t held_bytes_ = 0;                          // of pkts_ at or after next_
  uint64_t hold_since_ = 0, last_us_ = 0;  // last_us_: the stream's last datagram
  struct Block {
    bool done = false, end = false;
    uint32_t base = 0;
    unsigned k = 0;
    struct Parity {
      uint8_t idx;
      std::vector<uint8_t> sym;  // 2 B length + maxlen
    };
    std::vector<Parity> parity;
  } blk_;  // the latest block with parity (k = 0: none); earlier ones are final
};

}  // namespace now
