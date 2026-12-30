// SPDX-License-Identifier: GPL-2.0-only
// The ground's venc FEC filter (protocols/venc-fec.md, ARCHITECTURE D3): sits
// between the receiver and --video-out and forwards source RTP only.
//
// - A datagram that is not RTP, or not the stream its parity names (by SSRC),
//   passes at once and untouched; so does every packet of a frame when none of
//   the last kFecArmFrames frames carried parity ("unarmed"), gap or not. A
//   stream without parity is therefore forwarded byte-identically. The window
//   lets a producer skip parity on a small frame (r = 0) without disarming the
//   next.
// - Unarmed with an ear (hold_l), video waits a little behind a gap, since the
//   other adapter may still bring the missing datagram: what is in order passes
//   at once; after a gap, later datagrams wait until it is filled, until one of
//   them has waited kEarHoldUs, or until more than kEarHoldPackets wait. Then
//   the gap is final. Nothing is dropped or changed, only put back in order: a
//   datagram later than that passes when it comes. Audio (kAudioPt: Opus; PCM
//   on this socket is not known as audio, and ends the wait) and
//   anything that is not RTP never wait; a step of kEarWindow or more, or
//   another SSRC, ends the wait (the stream restarted, or nothing can fill it).
// - Armed: in-order packets pass at once
//   and a copy is kept for the frame's blocks; after a gap, later packets wait.
//   A block holding k of its k + r symbols is rebuilt and released in order.
//   A frame without parity cannot be told from one whose parity is still to
//   come, so a gap in it, or a lost last packet, holds what follows until the
//   next frame's parity or the frame after it: at most about one frame.
// - L (parity byte 13): the frame's last parity datagram. Its frame's gaps
//   are final at it, not at the next frame's first datagram (a frame
//   interval later; nearly every frame is one block, so nearly every failed
//   block). A lost L, or a producer without it, falls back to that.
// - Give up by order: the link never reorders, so parity of a later block, or
//   a datagram of a later frame, means an earlier gap is final. A ground with
//   an ear (two receiving adapters) can reorder by their USB skew: a late
//   datagram of an earlier frame is then ignored (armed) or put in its place
//   or passed (unarmed, above), never ending the current frame, and a source already released is dropped. Release what
//   arrived, in order, with the gap. Backstops: kFecStallUs with nothing new,
//   and kFecHoldBytes held.
// - Parity is never forwarded. A new parity SSRC (a venc restart) flushes and
//   starts over; so does kFecResyncUs of silence, after which the 16-bit seq
//   can no longer be extended from the last one. And so does a run of
//   kFecLateRun datagrams that are all late: video is untagged (D28), and one
//   forged datagram with a timestamp or a seq far ahead would otherwise make
//   everything after it late, for hours.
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
inline constexpr unsigned kFecLateRun = 64;   // an ear's lag gives at most 63 (WIRE §7.6), and none in a row beside the other adapter
inline constexpr uint8_t kAudioPt = 98;       // venc's Opus, on the video socket (D3)
// The unarmed hold with an ear. How late one adapter's copy comes after the
// packet behind it from the other, measured on 2026-12-26 (BENCH) with two RTL8812BU
// on a PC, near field, ground muted: both at USB 3 at most 0.4 ms (1 to 2 % of
// the packets would come late at all), one at USB 2 at most 0.8 ms (47 %), and
// with every core busy 99 % within 2.6 ms, or 12 ms for the few late ones that
// the USB 2 one had missed. 5 ms leaves out 0.05 to 0.2 % of all then, and is less
// than a frame at 120 fps. It is also what a datagram lost at both adapters can
// cost, at most, once.
inline constexpr uint64_t kEarHoldUs = 5000;
inline constexpr size_t kEarHoldPackets = 16;  // twice what 5 ms brings: the timer decides, this bounds the memory
inline constexpr int kEarWindow = 64;          // the Receiver delivers nothing further behind (WIRE §7.6)
inline constexpr size_t kFecHoldBytes = 256 * kMaxPayload;  // waiting datagrams, at least 256 (the frame's copies kept
                                                      // for decoding are bounded by the frame itself)

class FecFilter {
 public:
  using Emit = std::function<void(const uint8_t*, size_t)>;
  explicit FecFilter(Emit emit) : emit_(std::move(emit)) {}

  void push(const uint8_t* d, size_t n, uint64_t now_us, uint32_t counter);
  // The backstops. `heard_us`: every datagram stamped before it has been
  // pushed. The ear's hold runs on it, so that a caller running late does not
  // give up a datagram that is waiting in an adapter's queue.
  void tick(uint64_t now_us, uint64_t heard_us);
  void tick(uint64_t now_us) { tick(now_us, now_us); }
  uint64_t due_us(uint64_t now_us) const;  // until tick() is needed; UINT64_MAX when nothing waits
  // With an ear (D35), L closes only once the ACKing adapter's
  // highest counter has reached L's: its retries may still fill a gap.
  // Unarmed, a gap waits for the other adapter (kEarHoldUs).
  bool hold_l = false;
  void reach(uint32_t acker_top);

  uint64_t recovered = 0;      // source packets rebuilt from parity
  uint64_t parity_pkts = 0;    // parity datagrams received
  uint64_t failed_blocks = 0;  // releases that skipped a lost packet
  uint64_t late_dropped = 0;   // sources come after their frame or block was released (two adapters reorder)
  uint64_t reordered = 0;      // unarmed, an ear: put back in order behind a gap
  uint64_t late_passed = 0;    // unarmed, an ear: come after their gap was given up, passed out of order

 private:
  void parity(const uint8_t* d, size_t n, uint64_t now_us, uint32_t counter);
  void new_frame(uint32_t ts);
  void resync(uint16_t seq, uint32_t ts, uint64_t now_us);
  void restart(uint16_t seq, uint32_t ts);
  bool late(uint16_t seq, uint32_t ts);
  bool earlier(uint32_t ts) const { return int32_t(ts - ts_) < 0; }  // than the current frame
  void end_frame();
  void try_decode();
  void drain(uint64_t now_us);
  void give_up(uint32_t end);
  uint32_t ext(uint16_t seq) const;
  void release(const std::vector<uint8_t>& p);
  uint32_t end_all() const;
  void pass(const uint8_t* d, size_t n, uint64_t now_us);
  void ear_release(uint32_t upto);

  Emit emit_;
  bool armed() const { return since_parity_ < kFecArmFrames; }

  bool have_ssrc_ = false, frame_parity_ = false, l_wait_ = false;
  unsigned since_parity_ = kFecArmFrames;  // frames ended without parity since the last with
  unsigned late_run_ = 0;                  // late datagrams in a row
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

  // The unarmed hold with an ear.
  struct Waiting {
    uint64_t since;
    std::vector<uint8_t> p;
  };
  std::multimap<uint32_t, Waiting> ear_wait_;  // by extended seq; a repeated seq passes too, as it does unheld
  uint32_t ear_ssrc_ = 0, ear_next_ = 0;       // ear_next_: the next in order (extended seq), 0 = none yet
};

}  // namespace now
