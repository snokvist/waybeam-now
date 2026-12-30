// SPDX-License-Identifier: GPL-2.0-only
// The receiver rules of docs/WIRE.md §7, as a pure state machine. One Receiver
// per process, for the one peer. Feed it every FCS-clean MPDU (FCS stripped);
// it says what to do with the frame and keeps the state a RECEIPT reports.
//
// Control (D29): a control DATA frame is delivered only when its tag verifies
// under the PSK against this end's control nonce, and it passes the control
// replay state (WIRE §7, step 6), which only verified frames change: an
// untagged video frame that flips the peer epoch (§7.4) cannot reopen it.
// A verified frame from a new sender epoch is not delivered and moves this
// end to a new nonce, so nothing tagged before verifies again. The nonce
// starts random (the caller's draw); each move derives the next one under the
// PSK, so without the key it cannot be predicted (receipts are untagged: a
// predictable next nonce could be announced in a forged receipt and the
// sender's frames under it harvested for a later replay).
//
// RC (D32): a control frame with the RC flag is replay-checked against its
// own counter, delivered like control, and kept out of the receipt
// statistics (it is never acknowledged, and its counter is not the frame
// counter); gaps in that counter are counted as RC lost.
//
// Resync (WIRE §7.8): video and receipts are untagged, so one forged frame can
// put `highest` or the receipt sequence far ahead, and every real frame after
// it would be a duplicate. A run of the peer's frames, rising but far below,
// says the high value was never the peer's: this end goes back to them.
//
// Not thread-safe: the caller serialises on_frame and make_receipt.
#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>

#include "now/wire.h"

namespace now {

enum class Drop : uint8_t {
  None = 0,
  Foreign,      // §7.1: not Data/0, ToDS/FromDS set, short, or wrong addr1/2/3
  BadMagic,     // §7.2: magic or version
  Malformed,    // §7.3: epoch 0, unknown type, bad length
  Duplicate,    // §7.6: DATA counter not above `highest`
  StaleReceipt, // §7.7: receipt sequence not above the last accepted
  NoKey,        // §7.6: a control frame at an end without a PSK
  BadTag,       // §7.6: the control tag does not verify
  NewControlEpoch,  // §7.6: verified, from a new sender epoch: not delivered, nonce moved
  kCount
};

struct Verdict {
  // Command: a link command (WIRE §4: JUMP, D32; MODE, D39), for the link itself, never an output.
  enum class Kind : uint8_t { Drop, Deliver, Command, Receipt, Heard };
  Kind kind = Kind::Drop;
  Drop drop = Drop::None;
  bool peer_restarted = false;  // §7.4: tell the sender side (Sender::on_peer_restart)
  bool resynced = false;        // §7.8: DATA: `highest` went back to this frame's counter
  bool retry_bit = false;       // the 802.11 Retry bit of THIS copy (any copy, for cell 1)
  uint8_t mode = 0;             // the peer's throughput mode, link header byte 3 (D39); valid while heard()
  uint8_t rung = 0;             // DATA: the peer's auto rung plus one, flags bits 4-6 (D46); 0: none
  bool probe = false;           // DATA: and its probe, flags bit 7
  bool blind = false;           // DATA to the group address, RC aside (always there): the peer sends blind (D23)
  // Deliver: the datagram and its stream.
  bool video = false;
  bool rc = false;  // from the peer's RC slot (D32)
  const uint8_t* payload = nullptr;
  size_t payload_len = 0;
  uint32_t counter = 0;
  // Receipt: the decoded receipt and its sequence number, for the sender side.
  Receipt receipt;
  uint32_t receipt_seq = 0;
  // From this link's peer: everything but a frame §7.1–§7.3 rejects.
  bool heard() const { return drop != Drop::Foreign && drop != Drop::BadMagic && drop != Drop::Malformed; }
};

// §7.8: when to go back to the peer's own counters. An adapter follows the peer
// while each of its frames is a little above the one before; a forged frame far
// ahead is one jump. With an ear (D35) either adapter may lag, and its backlog
// then looks the same as a real stream under a forged `top`: what tells them
// apart is the other adapter, which follows the peer near `top` if `top` is real.
class Resync {
 public:
  constexpr Resync(uint32_t far, uint32_t run, uint32_t silent) : far_(far), run_(run), silent_(silent) {}
  // Each counter heard, `ear` or not. True: `top` was not the peer's, `c` is.
  bool step(bool ear, uint32_t c, uint32_t top) {
    Track &me = t_[ear], &other = t_[!ear];
    me.since = 0, other.since++;
    if (c == me.last) return false;  // a resend
    if (c < me.last || c - me.last > kStep) me.n = me.behind = 0;
    me.n++;
    me.last = c;
    if (c > top || top - c < far_) return me.behind = 0, false;  // nearer: it catches up by itself
    if (++me.behind < run_) return false;  // after an outage the other adapter may only be first past it
    if (other.n >= run_ / 4 && other.last <= top && top - other.last < far_ && other.since < silent_) return false;
    clear();
    return true;
  }
  void clear() { t_[0] = t_[1] = {}; }

 private:
  static constexpr uint32_t kStep = 64;
  struct Track {
    uint32_t last = 0, n = 0;  // its last counter; frames in a row that followed
    uint32_t behind = 0;       // the last ones of those, far below `top`
    uint32_t since = 0;        // the other adapter's frames since its last
  } t_[2];
  uint32_t far_, run_, silent_;
};

class Receiver {
 public:
  // §7.8. DATA: 64 is also the ear's window; 32 frames are 30 to 70 ms of video.
  // Receipts: 32 behind catch up in 0.8 s, 8 are 0.2 s; the link stays up for 1 s.
  // Silent: so many of one adapter's without one of the other's, and the other is
  // gone, not ahead: 1 to 2 s, far more than either has been seen to lag (fec.h).
  static constexpr uint32_t kDataFar = 64, kDataRun = 32, kDataSilent = 1024;
  static constexpr uint32_t kReceiptFar = 32, kReceiptRun = 8, kReceiptSilent = 64;

  // `nonce`: the first control nonce, random and never 0; ignored without a PSK.
  Receiver(uint16_t link_id, uint8_t role, const std::optional<Psk>& psk = std::nullopt, uint32_t nonce = 1)
      : own_(node_addr(link_id, role)), peer_(node_addr(link_id, role ? 0 : 1)),
        group_(group_addr(link_id)), link_(link_addr(link_id)), psk_(psk), nonce_(nonce ? nonce : 1) {}

  // `acker` false: from a ground's ear (D35), a receive-only second
  // adapter. Delivered and counted like any frame, but never marks the peer
  // heard (§7.5): heard_ago tells the peer its unicast will be ACKed.
  Verdict on_frame(const uint8_t* mpdu, size_t len, bool acker = true) {
    Verdict v;
    // §7.1 (FCS is the radio layer's: only clean frames reach here).
    auto f = view_mpdu(mpdu, len);
    if (!f || f->fc0 != 0x08 || (f->fc1 & 0x03) != 0 || f->addr3 != link_ || f->addr2 != peer_ ||
        (f->addr1 != own_ && f->addr1 != group_))
      return drop(v, Drop::Foreign);
    // §7.2
    if (f->hdr.magic != kMagic || f->hdr.version != kVersion) return drop(v, Drop::BadMagic);
    // §7.3
    const LinkHeader& h = f->hdr;
    const bool video = (h.flags & kFlagVideo) != 0;
    if (h.epoch == 0) return drop(v, Drop::Malformed);
    if (h.type == kTypeReceipt) {
      if (f->payload_len != kReceiptLen) return drop(v, Drop::Malformed);
    } else if (h.type == kTypeData) {
      const size_t min = video ? 1 : 1 + kTagLen;  // a control frame carries its tag
      if (f->payload_len < min || f->payload_len > kMaxPayload) return drop(v, Drop::Malformed);
    } else {
      return drop(v, Drop::Malformed);
    }
    v.retry_bit = f->retry();
    v.mode = h.mode;
    if (h.type == kTypeData) {
      v.rung = uint8_t((h.flags & kFlagRungMask) >> kFlagRungShift), v.probe = h.flags & kFlagProbe;
      v.blind = f->addr1 == group_ && !(h.flags & kFlagRc);
    }
    // §7.4
    if (!has_peer_ || h.epoch != peer_epoch_) {
      has_peer_ = true;
      peer_epoch_ = h.epoch;
      highest_ = unique_ = retried_ = acker_top_ = 0;
      ear_only_ += only(64), seen_[0] = seen_[1] = 0;
      last_receipt_seq_ = 0;
      data_sync_.clear(), receipt_sync_.clear();
      v.peer_restarted = true;
    }
    // §7.5
    if (acker) heard_this_interval_ = true;
    else ear_ = true;
    // §7.6: control passes its tag and replay state first (D29); then both
    // streams count in the receipt statistics, and video is a duplicate unless
    // its counter is new.
    if (h.type == kTypeData) {
      const bool rc = !video && (h.flags & kFlagRc);
      if (!video) {
        const Drop d = control(h, mpdu, len, rc);
        if (d != Drop::None) return drop(v, d);
      }
      if (!rc) {  // RC is on its own counter, outside the receipt statistics
        if (data_sync_.step(!acker, h.counter, highest_)) resync(h.counter), v.resynced = true;
        if (video && acker) acker_top_ = std::max(acker_top_, h.counter);  // its duplicates too
        const bool fresh = h.counter > highest_;
        if (fresh) {
          const uint32_t s = h.counter - highest_;
          ear_only_ += only(s);
          for (uint64_t& w : seen_) w = s >= 64 ? 0 : w << s;
          if (video) seen_[!acker] |= 1;  // video only: control dedupes on its own counter
          highest_ = h.counter;
          unique_++;
          // With an ear, `retried` is the acker's: a copy only the ear heard
          // first would hide the acker's retries from the camera's rule (D46).
          if (f->retry() && (acker || !video)) retried_++;
        }
        if (!fresh && video) {  // a duplicate still counts as heard (§5)
          // With an ear, below `highest` but never heard (two adapters
          // reorder; the air does not): delivered now, late, so the FEC
          // filter's gap fills at once instead of waiting for parity. Too old
          // to tell, or no ear: a duplicate, as §7.6.
          const uint32_t d = highest_ - h.counter;
          if (d >= 64 || !h.counter) return drop(v, Drop::Duplicate);
          const bool heard = (seen_[0] | seen_[1]) >> d & 1;
          // (The bounds hold by themselves, but not after a resync: it forgets what was heard.)
          if (acker && f->retry() && !(seen_[0] >> d & 1) && retried_ < unique_) retried_++;  // the acker's first copy, as without an ear
          seen_[!acker] |= uint64_t(1) << d;  // this adapter heard it too (ear_only)
          if (heard || !ear_) return drop(v, Drop::Duplicate);
          late_++;
          if (unique_ < highest_) unique_++;
        }
      }
      v.kind = !video && (h.flags & kFlagCommand) ? Verdict::Kind::Command : Verdict::Kind::Deliver;
      v.video = video;
      v.rc = rc;
      v.payload = f->payload;
      v.payload_len = f->payload_len - (video ? 0 : kTagLen);
      v.counter = h.counter;
      return v;
    }
    // §7.7, §7.8
    if (!receipt_sync_.step(!acker, h.counter, last_receipt_seq_) && h.counter <= last_receipt_seq_)
      return drop(v, Drop::StaleReceipt);
    last_receipt_seq_ = h.counter;
    v.kind = Verdict::Kind::Receipt;
    v.receipt = *decode_receipt(f->payload, f->payload_len);
    v.receipt.heard_dbm = h.flags < 128 ? int8_t(-h.flags) : int8_t(0);
    v.receipt_seq = h.counter;
    return v;
  }

  // The RECEIPT payload for the interval that ends now, then rolls the
  // interval: heard_ago is 0 when the peer was heard during it, else the
  // number of intervals since, saturating at 255; 255 with no peer (§5).
  Receipt make_receipt() {
    Receipt r;
    r.peer_epoch = has_peer_ ? peer_epoch_ : 0;
    r.highest = highest_;
    r.unique = unique_;
    r.retried = retried_;
    r.ctl_nonce = psk_ ? nonce_ : 0;
    r.key_check = psk_ ? key_check(*psk_, nonce_) : 0;  // D34
    if (!has_peer_) {
      r.heard_ago = 255;
    } else if (heard_this_interval_) {
      r.heard_ago = 0;
      since_heard_ = 1;
    } else {
      r.heard_ago = uint8_t(since_heard_ > 255 ? 255 : since_heard_);
      if (since_heard_ < 255) since_heard_++;
    }
    heard_this_interval_ = false;
    return r;
  }

  bool has_peer() const { return has_peer_; }
  uint32_t peer_epoch() const { return peer_epoch_; }
  uint32_t highest() const { return highest_; }
  uint32_t unique() const { return unique_; }
  uint32_t retried() const { return retried_; }
  uint64_t drops(Drop d) const { return drops_[size_t(d)]; }
  uint32_t nonce() const { return nonce_; }
  uint64_t rc_delivered() const { return rc_delivered_; }
  uint64_t rc_lost() const { return rc_lost_; }  // gaps in the RC counter, within one sender epoch
  uint32_t acker_top() const { return acker_top_; }  // the ACKing adapter's highest video counter
  uint64_t late() const { return late_; }  // video delivered below `highest` (out of order), within 64
  uint64_t ear_only() const { return ear_only_; }  // counters only the ear heard, once 64 behind

 private:
  // §7.8: back to just below `counter`, which is then new. `unique` counted the
  // forged frames too: it stays at most `highest`, and `retried` at most
  // `unique`, or the peer would reject every receipt from now on (WIRE §8).
  void resync(uint32_t counter) {
    highest_ = counter - 1;
    unique_ = std::min(unique_, highest_);
    retried_ = std::min(retried_, unique_);
    acker_top_ = 0;
    ear_only_ += only(64), seen_[0] = seen_[1] = 0;
  }

  Verdict drop(Verdict& v, Drop d) {
    v.kind = Verdict::Kind::Drop;
    v.drop = d;
    drops_[size_t(d)]++;
    return v;
  }

  // §7.6 for a control frame (D29): the tag and the control replay state.
  // None: deliver it.
  Drop control(const LinkHeader& h, const uint8_t* mpdu, size_t len, bool rc) {
    if (!psk_) return Drop::NoKey;
    if (!verify_control_tag(*psk_, nonce_, mpdu, len)) return Drop::BadTag;
    if (ctl_epoch_ && h.epoch != ctl_epoch_) {
      // The peer restarted, or a recording from before it did: either way,
      // nothing tagged under the old nonce may verify again.
      ctl_highest_ = rc_highest_ = 0;
      nonce_ = next_nonce(*psk_, nonce_, h.epoch);
      ctl_epoch_ = h.epoch;
      return Drop::NewControlEpoch;
    }
    ctl_epoch_ = h.epoch;
    uint32_t& top = rc ? rc_highest_ : ctl_highest_;
    if (h.counter <= top) return Drop::Duplicate;
    if (rc) {
      if (rc_highest_) rc_lost_ += h.counter - rc_highest_ - 1;  // not across a start or a move
      rc_delivered_++;
    }
    top = h.counter;
    return Drop::None;
  }

  Mac own_, peer_, group_, link_;
  bool has_peer_ = false;
  uint32_t peer_epoch_ = 0;
  uint32_t highest_ = 0, unique_ = 0, retried_ = 0, acker_top_ = 0;
  // Video counters heard, [0] by the acker, [1] by the ear: bit d is highest_ - d.
  uint64_t seen_[2] = {}, late_ = 0, ear_only_ = 0;
  bool ear_ = false;  // a frame has come from an ear
  uint64_t only(uint32_t s) const {  // the ear's alone among the s oldest bits, about to slide out
    const uint64_t e = seen_[1] & ~seen_[0];
    return uint64_t(__builtin_popcountll(s >= 64 ? e : e >> (64 - s)));
  }
  uint32_t last_receipt_seq_ = 0;
  Resync data_sync_{kDataFar, kDataRun, kDataSilent}, receipt_sync_{kReceiptFar, kReceiptRun, kReceiptSilent};  // §7.8
  std::optional<Psk> psk_;
  uint32_t nonce_;
  uint32_t ctl_epoch_ = 0, ctl_highest_ = 0, rc_highest_ = 0;  // the control replay state: verified frames only
  uint64_t rc_delivered_ = 0, rc_lost_ = 0;
  bool heard_this_interval_ = false;
  uint32_t since_heard_ = 255;  // never heard by the acker (an ear alone never marks it, §7.5)
  uint64_t drops_[size_t(Drop::kCount)] = {};
};

}  // namespace now
