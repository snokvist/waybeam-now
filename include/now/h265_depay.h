// SPDX-License-Identifier: GPL-2.0-only
// RTP H.265 depacketizer (RFC 7798): single NAL units, aggregation packets
// (48) and fragmentation units (49) in; whole Annex-B access units out.
//
// Ported from waybeam-hub's sstar_h265_depay (src/pixelpilot/h265_depay.c,
// hub 69f98d6), the depayloader the fleet's GDR streams are proven on, with
// its rules kept and GStreamer removed:
// - A sequence gap marks the AU in progress damaged (or, at an AU boundary,
//   the next one) and drops the fragment in progress. A duplicate is ignored.
// - A packet less than kReorderPackets behind the last one, of the same SSRC, came
//   late (or again) and is left out: its place has passed, and it does no more harm
//   than one that never came. (now_link puts an ear's late packets back in order
//   before this.) Another SSRC is a restarted sender: a gap, whatever its numbers.
//   (One that keeps its SSRC and starts again that close behind loses those few, without a flag. venc draws a new one.)
// - A timestamp change without a marker closes the AU in progress, damaged.
// - The marker bit closes the AU.
// - A damaged AU is still emitted, flagged (the hub's emit-partial-au, which
//   its pipeline turns on): a GDR stream has no keyframe to wait for, and
//   the decoder conceals better than a freeze.
// - An AU with nothing left to emit (its first fragment lost, say) marks the
//   next one damaged, as one lost whole does (operator, 2026-12-23).
// - Not flagged: a first AU joined part-way (nothing says what came before
//   it), and AUs lost at the very end (nothing follows to carry the flag).
// Packets with payload type 100 (venc FEC parity, coordination
// protocols/venc-fec.md) are ignored; now_link already strips them. Payload
// type 98 is venc's Opus audio, interleaved on the same socket when venc has
// outgoing.audioPort 0 (waybeam-now D3): handed to the audio sink, never
// latched as video.
// For a ground app: it takes what now_link --video-out sends. now_link itself
// does not use it, and the link knows nothing of the codec (D3). Moved from
// now-studio (src/rtp.h, 0684bea). The hub's file is MIT licensed.
// Pure code: no I/O, no clock.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace now {

inline uint8_t nal_type(const uint8_t* nal) { return (nal[0] >> 1) & 0x3f; }

struct AccessUnit {
  std::vector<uint8_t> data;  // Annex B: 00 00 00 01 before each NAL
  uint32_t rtp_ts = 0;
  bool damaged = false;
  bool irap = false;  // holds a NAL of type 16..23
  std::vector<uint8_t> sps;  // its SPS NAL (33), empty if none: a decoder that joined needs one
};

struct DepayStats {
  uint64_t packets = 0;      // RTP packets accepted
  uint64_t bad = 0;          // not RTP, or a malformed payload
  uint64_t parity = 0;       // PT 100, ignored
  uint64_t dup = 0;
  uint64_t late = 0;         // a little behind the last one, left out
  uint64_t gaps = 0;         // sequence discontinuities
  uint64_t aus = 0;          // AUs emitted
  uint64_t damaged_aus = 0;  // of which flagged damaged
  uint64_t irap_aus = 0;     // of which with an IRAP NAL
  uint64_t sps_aus = 0;      // of which with an SPS
  uint64_t oversize = 0;     // AUs dropped above kMaxAuBytes
  uint64_t foreign = 0;      // packets of another payload type than the first one seen, dropped
  uint64_t audio = 0;        // PT 98, to the audio sink
  uint64_t audio_lost = 0;   // PT 98 missing by sequence
  uint64_t audio_dup = 0;    // PT 98 duplicates, dropped
};

class H265Depay {
 public:
  using Sink = std::function<void(AccessUnit&&)>;
  using AudioSink = std::function<void(const uint8_t* payload, size_t n, uint16_t seq, uint32_t ts)>;
  static constexpr size_t kMaxAuBytes = 4 << 20;
  static constexpr uint8_t kParityPt = 100;
  static constexpr uint8_t kAudioPt = 98;
  static constexpr uint16_t kReorderPackets = 64;  // less far behind is late, not a restart (now_link delivers nothing later: WIRE §7.6)
  static constexpr unsigned kRelatchPackets = 64;  // other-type packets in a row that move the lock

  explicit H265Depay(Sink sink, AudioSink audio = nullptr) : sink_(std::move(sink)), audio_(std::move(audio)) {}
  void push(const uint8_t* p, size_t n);
  const DepayStats& stats() const { return st_; }

 private:
  void finish(bool damaged);
  bool depayload(const uint8_t* p, size_t n);
  void append(const uint8_t* nal, size_t n);
  void note(const uint8_t* nal, size_t n);

  Sink sink_;
  AudioSink audio_;
  DepayStats st_;
  AccessUnit au_;
  bool have_au_ = false;
  std::vector<uint8_t> fu_;  // the NAL being reassembled, with its start code
  bool in_fu_ = false;
  bool lost_ = false;  // data lost since the last AU closed: the next AU is damaged
  size_t last_au_bytes_ = 0;
  int pt_ = -1;  // locked on the first video packet
  unsigned foreign_run_ = 0;  // other-type packets since the last one of pt_
  bool have_seq_ = false;
  uint16_t last_seq_ = 0;
  uint32_t ssrc_ = 0;  // of last_seq_
  bool have_aseq_ = false;  // the audio stream's own sequence
  uint16_t last_aseq_ = 0;
};

}  // namespace now
