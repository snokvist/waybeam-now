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
// Not thread-safe: the caller serialises every call.
#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

#include "now/queue.h"
#include "now/receiver.h"
#include "now/sender.h"
#include "now/wire.h"

namespace now {

inline constexpr uint8_t kFloorMcs = 2;  // D16: receipts and control
inline constexpr uint8_t kTopMcs = 5;    // D15: the home rate is kFloorMcs..kTopMcs
inline constexpr uint8_t kRcMcs = kFloorMcs - 1;  // D32: the RC slot, one below the floor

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
  uint8_t home = 4;    // D6: the video rate, kFloorMcs..kTopMcs
  std::optional<Psk> psk;  // D29: none = no control either way
  uint32_t ctl_nonce = 1;  // D29: this end's first control nonce, random, never 0
};

class Link {
 public:
  static constexpr uint32_t kCapKbps = 8000;      // D14
  static constexpr uint64_t kReceiptIntervalMs = 25;  // WIRE §7: receipt_frame() this often
  static constexpr uint64_t kRcIntervalMs = 4;        // D32: the RC slot at most this often
  enum class Next : uint8_t { None, Frame, Wrap };

  explicit Link(const LinkConfig& c)
      : c_(c), own_(node_addr(c.link_id, c.role)), peer_(node_addr(c.link_id, c.role ? 0 : 1)),
        group_(group_addr(c.link_id)), link_(link_addr(c.link_id)), rx_(c.link_id, c.role, c.psk, c.ctl_nonce), tx_(c.epoch) {}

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

  // D32, the synced jump (ground): "channel `ch` at `deadline_ms`", sent
  // every kJumpRepeatMs from now until the deadline, ahead of everything
  // else, each stamped with the time left when handed over. Needs the key;
  // a new call replaces the last.
  static constexpr uint64_t kJumpRepeatMs = 50;
  void announce_jump(uint8_t ch, uint64_t deadline_ms) {
    jump_ch_ = ch;
    jump_deadline_ms_ = deadline_ms;
    jump_next_ms_ = 0;
  }
  // When next() will next have a JUMP to hand over; 0: none pending.
  uint64_t jump_due_ms(uint64_t now_ms) const { return jump_pending(now_ms) ? std::max(jump_next_ms_, now_ms) : 0; }

  // What to hand over now, if anything: a due JUMP (D32), then RC (paced,
  // kRcMcs, always to the group address, its own counter), then control at
  // the floor, then video at the home rate. Up: to the peer; down: to the
  // group address (D23). Wrap: a counter would wrap; the process must exit
  // and be restarted (WIRE §3).
  Next next(uint64_t now_ms, Handover* out) {
    const bool up = tx_.link_up(now_ms);
    // The JUMP is built here, not queued: ms_left is the time left at handover.
    const bool jump = jump_pending(now_ms) && now_ms >= jump_next_ms_;
    uint8_t jb[kJumpLen];
    std::optional<Datagram> d;
    if (jump) {
      jump_next_ms_ = now_ms + kJumpRepeatMs;
      encode_jump(JumpCmd{jump_ch_, uint16_t(std::min<uint64_t>(jump_deadline_ms_ - now_ms, 0xFFFF))}, jb);
    } else {
      const unsigned allowed = bit(Stream::Video) | (keyed() ? bit(Stream::Control) : 0) |
                               (keyed() && rc_open(now_ms) ? bit(Stream::Rc) : 0);
      if (!(d = q_.pop(now_ms, allowed))) return Next::None;
    }
    const Stream s = jump ? Stream::Control : d->stream;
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
    out->mcs = rc ? kRcMcs : video && up ? c_.home : kFloorMcs;  // blind video at the floor rate (D23)
    out->blind = !up && !rc;
    out->age_ms = jump ? 0 : uint32_t(TxQueues::age(now_ms, d->t_ms));
    const uint8_t flags = jump ? kFlagCommand : rc ? kFlagRc : video ? kFlagVideo : 0;
    build_mpdu(up && !rc ? peer_ : group_, own_, link_, header(kTypeData, flags, c), jump ? jb : d->data.data(),
               jump ? sizeof jb : d->data.size(), &out->mpdu);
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
    if (r.v.kind == Verdict::Kind::Receipt) {
      r.j = tx_.on_receipt(r.v.receipt, now_ms);
      peer_nonce_ = r.v.receipt.ctl_nonce;
      peer_km_ = key_match(c_.psk, peer_nonce_, r.v.receipt.key_check);
    }
    return r;
  }

  // The capacity statement (ARCHITECTURE §6, WIRE §9), every 100 ms: the
  // cap while the link is up, 0 while it is down; it never follows the
  // radio (D7). `queue_ms` and `expired` are the video stream's.
  Statement statement(uint64_t now_ms) {
    Statement s;
    s.link_up = tx_.link_up(now_ms);
    s.capacity_kbps = s.link_up ? kCapKbps : 0;
    s.queue_ms = q_.video_age_ms(now_ms);
    s.expired = uint32_t(q_.stats().expired[1]);
    return s;
  }

  uint8_t video_mcs() const { return c_.home; }
  uint32_t peer_nonce() const { return peer_nonce_; }  // 0: unknown, or the peer holds no PSK
  // Whose key the peer holds, from its last receipt (D34); Unknown before
  // one, or from a build without the check.
  KeyMatch peer_key() const { return peer_km_; }
  // Control, RC and a jump can reach the peer: both ends hold a key, and its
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
    h.epoch = c_.epoch;
    h.counter = counter;
    return h;
  }

  LinkConfig c_;
  Mac own_, peer_, group_, link_;
  Receiver rx_;
  Sender tx_;
  TxQueues q_;
  bool jump_pending(uint64_t now_ms) const { return jump_ch_ && now_ms < jump_deadline_ms_ && keyed(); }
  bool rc_open(uint64_t now_ms) const { return !rc_counter_ || now_ms - last_rc_ms_ >= kRcIntervalMs; }

  uint32_t rcpt_seq_ = 0;
  uint32_t peer_nonce_ = 0;
  KeyMatch peer_km_ = KeyMatch::Unknown;
  uint32_t rc_counter_ = 0;  // RC's own counter (WIRE §3); also how many were sent
  uint64_t last_rc_ms_ = 0;
  uint8_t jump_ch_ = 0;  // 0: no jump announced
  uint64_t jump_deadline_ms_ = 0, jump_next_ms_ = 0;
};

}  // namespace now
