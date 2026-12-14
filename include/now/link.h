// SPDX-License-Identifier: GPL-2.0-or-later
// One end of the link, without the radio: the receiver rules (WIRE §7), the
// sender rules and link up/down (§8, ARCHITECTURE §5.5) and the stream queues
// (§5.2), wired together. It builds every frame it hands over and
// reads every frame it is given, so two Links passing MPDUs to each other in
// memory are a whole link with no radio (tests/link_test.cpp).
//
// The caller owns time, the radio and the threads: it calls receipt_frame()
// every kReceiptIntervalMs, next() whenever it may send, on_frame() for every
// received MPDU, and push() for every datagram from an application. There is
// no flow control here (D20): a frame is handed over as soon as it is next;
// the chip's lifetime expires what waits too long. While the link is down a
// frame still goes, group-addressed: once, with no ACK (D23).
//
// Control (D29) goes only with a PSK and once the peer's control nonce is
// known from its receipts, and not while their key check says another key
// (D34); until then it waits in its queue (and expires at its deadline). Each control frame is tagged as it is handed over, so a
// nonce change never leaves a backlog tagged with the old one.
//
// The RC stream (D32) goes first of all, at most every 4 ms, to the group
// address (aired once, no ACK, so a lost one is never retried behind a newer
// one) at one MCS below the floor, tagged, on its own counter so receipts'
// loss figures never see it.
//
// The rates are the mode's (D39, D44): a camera's own, a ground's from the
// camera's last link header.
//
// Not thread-safe: the caller serialises every call.
#pragma once
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>
#include <vector>

#include "now/queue.h"
#include "now/receiver.h"
#include "now/sender.h"
#include "now/wire.h"

namespace now {

inline constexpr uint8_t kFloorMcs = 2;  // D15: the slowest rate that carries the 8 Mbit/s cap

// D39, D44, D45: the throughput modes. A mode is a cap and its rates: the
// floor, for receipts, control and commands (D16), with the RC slot one below
// it (D32); and video's: `video` while up, and video_floor while blind (D23),
// the slowest rate that carries the cap. The camera holds the mode and says it
// in every link header (WIRE §3); a ground has none and sends 0. Appended
// only: the index is on the wire.
struct Mode {
  uint32_t cap_kbps;
  uint8_t floor, video_floor, video;
};
// D46: auto (NOW_MODE_AUTO) has no cap or video rate of its own: they are
// its rung's (now_rungs), and its floor and blind video are MCS1 as in the
// range mode. With LinkConfig::auto_floor above 0 (auto at 100 fps) the
// rungs below it are not used, and blind video goes at that rung's MCS on
// its cap; the floor for receipts, control and commands stays MCS1.
inline constexpr Mode kModes[] = {{NOW_CAP_8_KBPS, 2, 2, 4},
                                  {NOW_CAP_12_KBPS, 2, 3, 4},
                                  {NOW_CAP_4_KBPS, 1, 1, 1},
                                  {0, 1, 1, 1}};  // the caps also in packaging/www (settings, dashboard.html) and in ground apps' mode lists
inline constexpr uint8_t kNumModes = std::size(kModes);
static_assert(NOW_MODE_AUTO == kNumModes - 1);

struct Handover {
  Stream stream = Stream::Video;
  uint32_t counter = 0;
  uint8_t mcs = kFloorMcs;
  std::vector<uint8_t> mpdu;  // without FCS
  bool blind = false;         // sent while down, to the group address (D23)
  uint32_t age_ms = 0;        // how long the datagram waited in the queue
};

struct LinkConfig {
  uint16_t link_id = 0;
  uint8_t role = 0;
  uint32_t epoch = 1;  // WIRE §3: random, never 0
  uint8_t mode = 0;    // D39: the camera's mode at start, an index into kModes
  uint8_t auto_floor = 0;  // D46 (camera): auto's lowest rung, an index into now_rungs; blind video goes at its MCS
  std::optional<Psk> psk;  // D29: none = no control either way
  uint32_t ctl_nonce = 1;  // D29: this end's first control nonce, random, never 0
};

class Link {
 public:
  static constexpr uint64_t kReceiptIntervalMs = 25;  // WIRE §7: receipt_frame() this often
  static constexpr uint64_t kRcIntervalMs = 4;        // D32: the RC slot at most this often
  enum class Next : uint8_t { None, Frame, Wrap };

  explicit Link(const LinkConfig& c)
      : c_(c), own_(node_addr(c.link_id, c.role)), peer_(node_addr(c.link_id, c.role ? 0 : 1)),
        group_(group_addr(c.link_id)), link_(link_addr(c.link_id)), rx_(c.link_id, c.role, c.psk, c.ctl_nonce), tx_(c.epoch),
        mode_(c.mode < kNumModes ? c.mode : 0), rung_(auto_floor()) {}

  // The RECEIPT for the interval that ends now, with the next sequence
  // number: group-addressed, at the floor rate (D16).
  std::vector<uint8_t> receipt_frame() {
    const Receipt r = rx_.make_receipt();
    uint8_t b[kReceiptLen];
    encode_receipt(r, b);
    return build_mpdu(group_, own_, link_, header(kTypeReceipt, 0, ++rcpt_seq_), b, sizeof b);
  }

  void push(Stream s, std::vector<uint8_t> data, uint64_t now_ms) { q_.push(s, std::move(data), now_ms); }

  // When next() will have RC to hand over although it has nothing now (RC
  // waits out kRcIntervalMs); 0: not waiting on that.
  uint64_t rc_due_ms(uint64_t now_ms) {
    if (!keyed() || !q_.waiting(Stream::Rc, now_ms) || rc_open(now_ms)) return 0;
    return last_rc_ms_ + kRcIntervalMs;
  }
  uint32_t rc_sent() const { return rc_counter_; }

  // The link commands (ground, WIRE §4): sent every kCmdRepeatMs from now
  // until `until_ms`, ahead of everything else. One at a time: a new call
  // replaces the last. They need the key.
  // D32, the synced jump: "channel `ch` at `deadline_ms`", each copy stamped
  // with the time left when handed over.
  static constexpr uint64_t kCmdRepeatMs = 50;
  void announce_jump(uint8_t ch, uint64_t deadline_ms) { announce(kCmdJump, ch, deadline_ms); }
  // D39: "use mode `mode`". Nothing is synced: the camera applies the first copy.
  void announce_mode(uint8_t mode, uint64_t until_ms) { announce(kCmdMode, mode, until_ms); }
  // When next() will next have a command to hand over; 0: none pending.
  uint64_t cmd_due_ms(uint64_t now_ms) const { return cmd_pending(now_ms) ? std::max(cmd_next_ms_, now_ms) : 0; }

  // D39 (camera): the mode, from the next frame on. False: not a mode.
  // Auto starts on its lowest rung.
  bool set_mode(uint8_t mode) {
    if (mode >= kNumModes) return false;
    if (mode != mode_) rung_ = auto_floor(), probe_ = false;
    mode_ = mode;
    return true;
  }
  uint8_t mode() const { return mode_; }
  // D46 (camera, auto): the rung, an index into now_rungs, from the next
  // frame on; with `probe`, video at the next rung's MCS on this rung's cap.
  // The link never picks one itself. False: not a rung (one below
  // auto_floor() is not), or not auto.
  bool set_rung(uint8_t rung, bool probe = false) {
    if (mode_ != NOW_MODE_AUTO || rung + probe >= NOW_RUNGS || rung < auto_floor()) return false;
    rung_ = rung;
    probe_ = probe;
    return true;
  }
  uint8_t rung() const { return rung_; }
  bool probing() const { return probe_; }
  // Auto's lowest rung (LinkConfig::auto_floor; one that is no rung counts as 0).
  uint8_t auto_floor() const { return c_.auto_floor < NOW_RUNGS ? c_.auto_floor : 0; }
  // The cap of the mode in the peer's last link header, a camera's; 0 before
  // any frame of it, or for a mode this build has not. Untagged, like video
  // (D28): a ground's rates follow it (D44), and a forged header moves them
  // only until the camera's next frame.
  // In auto, its rung's while one is known (peer_rung).
  uint32_t peer_cap_kbps(uint64_t now_ms) const {
    if (const uint8_t r = peer_rung(now_ms)) return now_rungs[r - 1].cap_kbps;
    return peer_mode_ < kNumModes ? kModes[peer_mode_].cap_kbps : 0;
  }
  // The mode in the peer's last link header; 0xFF before any frame of it.
  uint8_t peer_mode() const { return peer_mode_; }
  // D46: an auto camera's rung, 1 to NOW_RUNGS, from its last DATA frame (a
  // ground shows it; its rates do not follow it); 0: not in auto, or not
  // known, which it is not once no DATA frame came for kPeerRungMs (a fade:
  // the camera has gone to its lowest rung). Not the link's up: a view-only
  // ground's link is never up, and it still hears the camera.
  static constexpr uint64_t kPeerRungMs = 1000;
  uint8_t peer_rung(uint64_t now_ms) const {
    return peer_fresh(now_ms) && peer_mode_ == NOW_MODE_AUTO && peer_rung_ <= NOW_RUNGS ? peer_rung_ : 0;
  }
  // D23: the peer's last DATA frame came blind (to the group address), in any
  // mode; false once none came for kPeerRungMs, as peer_rung.
  bool peer_blind(uint64_t now_ms) const { return peer_fresh(now_ms) && peer_blind_; }
  // The camera's rung and probe: a camera's own, a ground's its camera's.
  uint8_t cam_rung(uint64_t now_ms) const { return c_.role == 0 ? (mode_ == NOW_MODE_AUTO ? rung_ + 1 : 0) : peer_rung(now_ms); }
  bool cam_probing(uint64_t now_ms) const { return cam_rung(now_ms) && (c_.role == 0 ? probe_ : peer_probe_); }

  // What to hand over now, if anything: a due command, then RC (paced, one
  // below the floor, always to the group address, its own counter), then
  // control at the floor, then video at video_mcs(), or at the mode's video
  // floor while blind (D23, D39, D44; a camera's in auto, its lowest rung's MCS). Up: to the peer; down: to the group address. Wrap: a
  // counter would wrap; the process must exit and be restarted (WIRE §3).
  Next next(uint64_t now_ms, Handover* out) {
    const bool up = tx_.link_up(now_ms);
    // A command is built here, not queued: a JUMP's ms_left is the time left at handover.
    const bool cmd = cmd_pending(now_ms) && now_ms >= cmd_next_ms_;
    uint8_t cb[kCmdMaxLen];
    size_t cn = 0;
    std::optional<Datagram> d;
    if (cmd) {
      cmd_next_ms_ = now_ms + kCmdRepeatMs;
      cn = encode_cmd(now_ms, cb);
    } else {
      const unsigned allowed = bit(Stream::Video) | (keyed() ? bit(Stream::Control) : 0) |
                               (keyed() && rc_open(now_ms) ? bit(Stream::Rc) : 0);
      if (!(d = q_.pop(now_ms, allowed))) return Next::None;
    }
    const Stream s = cmd ? Stream::Control : d->stream;
    const bool video = s == Stream::Video, rc = s == Stream::Rc;
    uint32_t c;
    if (rc) {
      if (rc_counter_ == UINT32_MAX) return Next::Wrap;
      c = ++rc_counter_;
      last_rc_ms_ = now_ms;
    } else if (!(c = tx_.take_counter())) {
      return Next::Wrap;
    }
    out->stream = s;
    out->counter = c;
    out->mcs = rc ? floor_mcs() - 1 : !video ? floor_mcs() : up ? video_mcs() : blind_mcs();
    out->blind = !up && !rc;
    out->age_ms = cmd ? 0 : uint32_t(TxQueues::age(now_ms, d->t_ms));
    const uint8_t flags = cmd ? kFlagCommand : rc ? kFlagRc : video ? kFlagVideo : 0;
    build_mpdu(up && !rc ? peer_ : group_, own_, link_, header(kTypeData, flags, c), cmd ? cb : d->data.data(),
               cmd ? cn : d->data.size(), &out->mpdu);
    if (!video) append_control_tag(*c_.psk, peer_nonce_, &out->mpdu);  // WIRE §4
    return Next::Frame;
  }

  struct Rx {
    Verdict v;    // Deliver: v.payload points into the caller's MPDU
    Judgement j;  // for a RECEIPT
  };

  // A received MPDU (FCS stripped and checked by the radio), at `now_ms`.
  // `acker`: Receiver::on_frame.
  Rx on_frame(const uint8_t* mpdu, size_t len, uint64_t now_ms, bool acker = true) {
    Rx r;
    r.v = rx_.on_frame(mpdu, len, acker);
    // The peer nonce is kept across a peer restart (§7.4): an untagged frame
    // can fake one, and clearing the nonce would stop RC and control until
    // the next receipt. A really restarted peer rejects the old nonce's tags
    // until its first receipt brings the new one, which costs the same.
    if (r.v.peer_restarted) tx_.on_peer_restart();
    if (r.v.heard()) peer_mode_ = r.v.mode;
    // From DATA only: a stale RECEIPT (an ear's second copy) is heard but carries none.
    if (r.v.heard() && r.v.kind != Verdict::Kind::Receipt && r.v.drop != Drop::StaleReceipt)
      peer_rung_ = r.v.rung, peer_probe_ = r.v.probe, peer_blind_ = r.v.blind, peer_rung_ms_ = now_ms;
    if (r.v.kind == Verdict::Kind::Receipt) {
      r.j = tx_.on_receipt(r.v.receipt, now_ms);
      peer_nonce_ = r.v.receipt.ctl_nonce;
      peer_km_ = key_match(c_.psk, peer_nonce_, r.v.receipt.key_check);
    }
    return r;
  }

  // The capacity statement (ARCHITECTURE §6, WIRE §9), every 100 ms: the
  // mode's cap, up or down (D44: a camera switched while down sets venc for
  // its mode at once); it never follows the radio (D7). `queue_ms` and
  // `expired` are the video stream's.
  Statement statement(uint64_t now_ms) {
    Statement s;
    s.link_up = tx_.link_up(now_ms);
    s.capacity_kbps = cap_kbps();
    s.queue_ms = q_.video_age_ms(now_ms);
    s.expired = uint32_t(q_.stats().expired[1]);
    s.mode = mode_;
    return s;
  }

  // D14, D39; in auto its rung's (D46).
  uint32_t cap_kbps() const { return mode_ == NOW_MODE_AUTO ? now_rungs[rung_].cap_kbps : kModes[mode_].cap_kbps; }
  // The video rate while up: the mode's (D45); a camera's in auto, its rung's (D46).
  uint8_t video_mcs() const { return c_.role == 0 && mode_ == NOW_MODE_AUTO ? now_rungs[rung_ + probe_].mcs : rates().video; }
  // Receipts, control and commands (D16, D44); the RC slot one below (D32).
  uint8_t floor_mcs() const { return rates().floor; }
  // Blind video's rate (D23): the mode's video floor; a camera's in auto, its lowest rung's MCS (MCS1 unless
  // auto_floor is set).
  uint8_t blind_mcs() const {
    return c_.role == 0 && mode_ == NOW_MODE_AUTO ? now_rungs[auto_floor()].mcs : rates().video_floor;
  }
  uint32_t peer_nonce() const { return peer_nonce_; }  // 0: unknown, or the peer holds no PSK
  // Whose key the peer holds, from its last receipt (D34); Unknown before
  // one, or from a build without the check.
  KeyMatch peer_key() const { return peer_km_; }
  // Control, RC and a command can reach the peer: both ends hold a key, and its
  // receipts do not say another one (D29, D34; a build without the check is
  // taken on trust).
  bool keyed() const { return c_.psk && peer_nonce_ && peer_km_ != KeyMatch::Other; }
  Sender& sender() { return tx_; }
  const Receiver& receiver() const { return rx_; }
  TxQueues& queues() { return q_; }

 private:
  LinkHeader header(uint8_t type, uint8_t flags, uint32_t counter) const {
    LinkHeader h;
    h.type = type;
    h.flags = flags;
    if (type == kTypeData && c_.role == 0 && mode_ == NOW_MODE_AUTO)  // D46
      h.flags |= uint8_t((rung_ + 1) << kFlagRungShift | (probe_ ? kFlagProbe : 0));
    h.mode = mode_;
    h.epoch = c_.epoch;
    h.counter = counter;
    return h;
  }

  // The mode the rates follow: a camera's own, a ground's camera's (D44).
  const Mode& rates() const { return kModes[c_.role == 0 ? mode_ : peer_mode_ < kNumModes ? peer_mode_ : 0]; }

  LinkConfig c_;
  Mac own_, peer_, group_, link_;
  Receiver rx_;
  Sender tx_;
  TxQueues q_;
  void announce(uint8_t cmd, uint8_t arg, uint64_t until_ms) {
    cmd_ = cmd;
    cmd_arg_ = arg;
    cmd_until_ms_ = until_ms;
    cmd_next_ms_ = 0;
  }
  bool cmd_pending(uint64_t now_ms) const { return cmd_ && now_ms < cmd_until_ms_ && keyed(); }
  // The pending command's payload into `out` (kCmdMaxLen); its length.
  size_t encode_cmd(uint64_t now_ms, uint8_t* out) const {
    if (cmd_ == kCmdMode) return encode_mode_cmd(cmd_arg_, out), kModeCmdLen;
    return encode_jump(JumpCmd{cmd_arg_, uint16_t(std::min<uint64_t>(cmd_until_ms_ - now_ms, 0xFFFF))}, out), kJumpLen;
  }
  bool rc_open(uint64_t now_ms) const { return !rc_counter_ || now_ms - last_rc_ms_ >= kRcIntervalMs; }

  uint32_t rcpt_seq_ = 0;
  uint32_t peer_nonce_ = 0;
  KeyMatch peer_km_ = KeyMatch::Unknown;
  uint32_t rc_counter_ = 0;  // RC's own counter (WIRE §3); also how many were sent
  uint64_t last_rc_ms_ = 0;
  uint8_t cmd_ = 0, cmd_arg_ = 0;  // the command announced (kCmdJump, kCmdMode) and its channel or mode; 0: none
  uint64_t cmd_until_ms_ = 0, cmd_next_ms_ = 0;
  uint8_t mode_;  // D39: this end's mode; a ground's stays 0
  uint8_t rung_ = 0;  // D46: auto's rung (a camera's)
  bool probe_ = false;  // D46: and video at the next rung's MCS
  uint8_t peer_mode_ = 0xFF;  // the mode in the peer's last link header (D39, D44); 0xFF: none heard yet
  // A DATA frame of the peer's came within kPeerRungMs; a time stamped before the frame is fresh.
  bool peer_fresh(uint64_t now_ms) const { return now_ms < peer_rung_ms_ + kPeerRungMs; }
  uint8_t peer_rung_ = 0;     // D46: the rung bits of the peer's last DATA frame (peer_rung)
  bool peer_probe_ = false;   // D46: and its probe bit
  bool peer_blind_ = false;   // D23: and its blind
  uint64_t peer_rung_ms_ = 0;  // D46: and when it came
};

}  // namespace now
