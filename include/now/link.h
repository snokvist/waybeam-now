// SPDX-License-Identifier: GPL-2.0-or-later
// One end of the link, without the radio: the receiver rules (WIRE §7), the
// sender arithmetic (§8), the rate loop (ARCHITECTURE §5.3) and the stream
// queues (§5.2), wired together. It builds every frame it hands over and
// reads every frame it is given, so two Links passing MPDUs to each other in
// memory are a whole link with no radio (tests/link_test.cpp).
//
// The caller owns time, the radio and the threads: it calls receipt_frame()
// every 25 ms, next() whenever it may send, on_frame() for every received
// MPDU, and push() for every datagram from an application.
//
// Not thread-safe: the caller serialises every call.
#pragma once
#include <cstdint>
#include <vector>

#include "now/capacity.h"
#include "now/queue.h"
#include "now/rate.h"
#include "now/receiver.h"
#include "now/sender.h"
#include "now/wire.h"

namespace now {

struct Handover {
  Stream stream = Stream::Video;
  uint32_t counter = 0;
  uint8_t mcs = RateLoop::kFloor;
  std::vector<uint8_t> mpdu;        // without FCS
  std::vector<uint8_t> trial_mpdu;  // empty, or the trial copy: send right after, at mcs + 1
};

struct LinkConfig {
  uint16_t link_id = 0;
  uint8_t role = 0;
  uint32_t epoch = 1;  // WIRE §3: random, never 0
  uint8_t home = 4;    // the operator's home rate (D15)
  // Bench cells 1–2 only: video at `home` with no rate loop.
  bool rate_loop = true;
};

class Link {
 public:
  enum class Next : uint8_t { None, Frame, Wrap };

  explicit Link(const LinkConfig& c)
      : c_(c), own_(node_addr(c.link_id, c.role)), peer_(node_addr(c.link_id, c.role ? 0 : 1)),
        group_(group_addr(c.link_id)), link_(link_addr(c.link_id)), rx_(c.link_id, c.role), tx_(c.epoch),
        loop_(c.home) {}

  // The RECEIPT for the interval that ends now, with the next sequence
  // number: group-addressed, at the floor rate (D16).
  std::vector<uint8_t> receipt_frame() {
    const Receipt r = rx_.make_receipt();
    uint8_t b[kReceiptLen];
    encode_receipt(r, b);
    return build_mpdu(group_, own_, link_, header(kTypeReceipt, 0, ++rcpt_seq_), b, sizeof b);
  }

  bool full(Stream s, uint64_t now_ms) { return q_.full(s, now_ms); }
  bool push(Stream s, std::vector<uint8_t> data, uint64_t now_ms) { return q_.push(s, std::move(data), now_ms); }

  // What to hand over now, if anything. Link down flushes the queued video
  // (§5.5) and the loop's timers run first. A frame is taken only while the
  // pacer allows one and DATA handover is allowed (link up, in-flight bound,
  // §8); control goes first, at the floor; video at the loop's rate, with a
  // trial copy when a batch wants one. Wrap: the frame counter would wrap;
  // the process must exit and be restarted (WIRE §3).
  Next next(uint64_t now_ms, bool pacer_ready, Handover* out) {
    const bool up = tx_.link_up(now_ms);
    if (!up) q_.flush_video(now_ms);
    if (c_.rate_loop && loop_.tick(up, now_ms)) rate_changed();
    if (!pacer_ready || !tx_.data_allowed(now_ms)) return Next::None;
    auto d = q_.pop(now_ms);
    if (!d) return Next::None;
    const uint32_t c = tx_.take_counter();
    if (!c) return Next::Wrap;
    frames_++;
    out->stream = d->stream;
    out->counter = c;
    out->mcs = RateLoop::kFloor;
    out->trial_mpdu.clear();
    uint8_t flags = 0;
    bool trial = false;
    if (d->stream == Stream::Video) {
      flags = kFlagVideo;
      video_bytes_ += d->data.size();
      out->mcs = c_.rate_loop ? loop_.rate() : c_.home;
      trial = c_.rate_loop && loop_.on_video(c, now_ms);
    }
    out->mpdu = build_mpdu(peer_, own_, link_, header(kTypeData, flags, c), d->data.data(), d->data.size());
    if (trial)  // WIRE §4: the same counter, group-addressed, aired once
      out->trial_mpdu =
          build_mpdu(group_, own_, link_, header(kTypeData, flags | kFlagTrial, c), d->data.data(), d->data.size());
    return Next::Frame;
  }

  struct Rx {
    Verdict v;    // Deliver: v.payload points into the caller's MPDU
    Judgement j;  // for a RECEIPT
  };

  // A received MPDU (FCS stripped and checked by the radio), at `now_ms`.
  Rx on_frame(const uint8_t* mpdu, size_t len, uint64_t now_ms) {
    Rx r;
    r.v = rx_.on_frame(mpdu, len);
    if (r.v.peer_restarted) {
      tx_.on_peer_restart();
      loop_.on_peer_restart();
    }
    if (r.v.kind == Verdict::Kind::Receipt) {
      r.j = tx_.on_receipt(r.v.receipt, now_ms);
      // Delivered, straight from the receipt's cumulative `unique` (the
      // Judgement skips the baseline receipt after a rate change).
      if (r.v.receipt.peer_epoch == c_.epoch) {
        const uint32_t u = r.v.receipt.unique;
        delivered_ += u >= last_unique_ ? u - last_unique_ : u;  // below: the peer restarted
        last_unique_ = u;
      }
      if (c_.rate_loop && loop_.on_receipt(r.v.receipt, r.v.receipt_seq, r.j, c_.epoch, now_ms)) rate_changed();
    }
    return r;
  }

  // The capacity statement (ARCHITECTURE §6, WIRE §9), every 100 ms.
  Statement statement(uint64_t now_ms) {
    CapacityInputs in;
    in.link_up = tx_.link_up(now_ms);
    in.at_floor = video_mcs() == RateLoop::kFloor;
    const uint64_t last = tx_.last_receipt_ms();
    in.receipts_fresh = last && now_ms <= last + CapacityMeter::kFreshMs &&
                        tx_.heard_ago() <= CapacityMeter::kFreshHeardAgo;
    in.delivered = delivered_;
    in.video_bytes = video_bytes_;
    in.frames = frames_;
    Statement s;
    s.queue_ms = q_.video_age_ms(now_ms);  // expires first, so the edge below is current
    in.video_empty = q_.video_empty();
    in.video_edge_ms = q_.video_edge_ms();
    s.link_up = in.link_up;
    s.capacity_kbps = cap_.tick(now_ms, in);
    s.expired = uint32_t(q_.stats().expired[1]);  // video only, like queue_ms (operator, 2026-11-20)
    return s;
  }
  bool is_short() const { return cap_.is_short(); }

  uint8_t video_mcs() const { return c_.rate_loop ? loop_.rate() : c_.home; }
  uint64_t rate_changes() const { return rate_changes_; }
  Sender& sender() { return tx_; }
  const RateLoop& loop() const { return loop_; }
  TxQueues& queues() { return q_; }
  const Receiver& receiver() const { return rx_; }

 private:
  LinkHeader header(uint8_t type, uint8_t flags, uint32_t counter) const {
    LinkHeader h;
    h.type = type;
    h.flags = flags;
    h.epoch = c_.epoch;
    h.counter = counter;
    return h;
  }

  void rate_changed() {  // WIRE §8: the next baseline is past this counter
    tx_.on_rate_change();
    rate_changes_++;
  }

  LinkConfig c_;
  Mac own_, peer_, group_, link_;
  Receiver rx_;
  Sender tx_;
  RateLoop loop_;
  TxQueues q_;
  CapacityMeter cap_;
  uint64_t delivered_ = 0, video_bytes_ = 0, frames_ = 0;
  uint32_t last_unique_ = 0;
  uint32_t rcpt_seq_ = 0;
  uint64_t rate_changes_ = 0;
};

}  // namespace now
