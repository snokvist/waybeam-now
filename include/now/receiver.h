// SPDX-License-Identifier: GPL-2.0-or-later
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
// Not thread-safe: the caller serialises on_frame and make_receipt.
#pragma once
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
  enum class Kind : uint8_t { Drop, Deliver, Receipt, Heard };
  Kind kind = Kind::Drop;
  Drop drop = Drop::None;
  bool peer_restarted = false;  // §7.4: tell the sender side (Sender::on_peer_restart)
  bool retry_bit = false;       // the 802.11 Retry bit of THIS copy (any copy, for cell 1)
  // Deliver: the datagram and its stream.
  bool video = false;
  const uint8_t* payload = nullptr;
  size_t payload_len = 0;
  // Receipt: the decoded receipt and its sequence number, for the sender side.
  Receipt receipt;
  uint32_t receipt_seq = 0;
  // From this link's peer: everything but a frame §7.1–§7.3 rejects.
  bool heard() const { return drop != Drop::Foreign && drop != Drop::BadMagic && drop != Drop::Malformed; }
};

class Receiver {
 public:
  // `nonce`: the first control nonce, random and never 0; ignored without a PSK.
  Receiver(uint16_t link_id, uint8_t role, const std::optional<Psk>& psk = std::nullopt, uint32_t nonce = 1)
      : own_(node_addr(link_id, role)), peer_(node_addr(link_id, role ? 0 : 1)),
        group_(group_addr(link_id)), link_(link_addr(link_id)), psk_(psk), nonce_(nonce ? nonce : 1) {}

  Verdict on_frame(const uint8_t* mpdu, size_t len) {
    Verdict v;
    auto drop = [&](Drop d) {
      v.kind = Verdict::Kind::Drop;
      v.drop = d;
      drops_[size_t(d)]++;
      return v;
    };
    // §7.1 (FCS is the radio layer's: only clean frames reach here).
    auto f = view_mpdu(mpdu, len);
    if (!f || f->fc0 != 0x08 || (f->fc1 & 0x03) != 0 || f->addr3 != link_ || f->addr2 != peer_ ||
        (f->addr1 != own_ && f->addr1 != group_))
      return drop(Drop::Foreign);
    // §7.2
    if (f->hdr.magic != kMagic || f->hdr.version != kVersion) return drop(Drop::BadMagic);
    // §7.3
    const LinkHeader& h = f->hdr;
    if (h.epoch == 0) return drop(Drop::Malformed);
    if (h.type == kTypeReceipt) {
      if (f->payload_len != kReceiptLen) return drop(Drop::Malformed);
    } else if (h.type == kTypeData) {
      const size_t min = (h.flags & kFlagVideo) ? 1 : 1 + kTagLen;  // a control frame carries its tag
      if (f->payload_len < min || f->payload_len > kMaxPayload) return drop(Drop::Malformed);
    } else {
      return drop(Drop::Malformed);
    }
    v.retry_bit = f->retry();
    // §7.4
    if (!has_peer_ || h.epoch != peer_epoch_) {
      has_peer_ = true;
      peer_epoch_ = h.epoch;
      highest_ = unique_ = retried_ = 0;
      last_receipt_seq_ = 0;
      v.peer_restarted = true;
    }
    // §7.5
    heard_this_interval_ = true;
    // §7.6
    if (h.type == kTypeData && !(h.flags & kFlagVideo)) return control(*f, mpdu, len, v);
    if (h.type == kTypeData) {
      if (h.counter > highest_) {
        highest_ = h.counter;
        unique_++;
        if (f->retry()) retried_++;
        v.kind = Verdict::Kind::Deliver;
        v.video = (h.flags & kFlagVideo) != 0;
        v.payload = f->payload;
        v.payload_len = f->payload_len;
        return v;
      }
      v.kind = Verdict::Kind::Drop;  // a duplicate still counts as heard (§5)
      v.drop = Drop::Duplicate;
      drops_[size_t(Drop::Duplicate)]++;
      return v;
    }
    // §7.7
    if (h.counter <= last_receipt_seq_) {
      v.kind = Verdict::Kind::Drop;
      v.drop = Drop::StaleReceipt;
      drops_[size_t(Drop::StaleReceipt)]++;
      return v;
    }
    last_receipt_seq_ = h.counter;
    v.kind = Verdict::Kind::Receipt;
    v.receipt = *decode_receipt(f->payload, f->payload_len);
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
  bool has_psk() const { return psk_.has_value(); }
  uint32_t nonce() const { return nonce_; }

 private:
  // §7.6 for a control frame (D29).
  Verdict control(const FrameView& f, const uint8_t* mpdu, size_t len, Verdict& v) {
    auto drop = [&](Drop d) {
      v.kind = Verdict::Kind::Drop;
      v.drop = d;
      drops_[size_t(d)]++;
      return v;
    };
    if (!psk_) return drop(Drop::NoKey);
    const size_t body = len - kTagLen;
    uint64_t tag = 0;
    for (int i = 7; i >= 0; i--) tag = (tag << 8) | mpdu[body + size_t(i)];
    if (tag != control_tag(*psk_, nonce_, mpdu, body)) return drop(Drop::BadTag);
    const LinkHeader& h = f.hdr;
    if (ctl_epoch_ && h.epoch != ctl_epoch_) {
      // The peer restarted, or a recording from before it did: either way,
      // nothing tagged under the old nonce may verify again.
      ctl_highest_ = 0;
      nonce_ = next_nonce(*psk_, nonce_, h.epoch);
      ctl_epoch_ = h.epoch;
      return drop(Drop::NewControlEpoch);
    }
    ctl_epoch_ = h.epoch;
    if (h.counter <= ctl_highest_) return drop(Drop::Duplicate);
    ctl_highest_ = h.counter;
    if (h.counter > highest_) {  // the receipt statistics count control too
      highest_ = h.counter;
      unique_++;
      if (f.retry()) retried_++;
    }
    v.kind = Verdict::Kind::Deliver;
    v.video = false;
    v.payload = f.payload;
    v.payload_len = f.payload_len - kTagLen;
    return v;
  }

  Mac own_, peer_, group_, link_;
  bool has_peer_ = false;
  uint32_t peer_epoch_ = 0;
  uint32_t highest_ = 0, unique_ = 0, retried_ = 0;
  uint32_t last_receipt_seq_ = 0;
  std::optional<Psk> psk_;
  uint32_t nonce_;
  uint32_t ctl_epoch_ = 0, ctl_highest_ = 0;  // the control replay state: verified frames only
  bool heard_this_interval_ = false;
  uint32_t since_heard_ = 1;
  uint64_t drops_[size_t(Drop::kCount)] = {};
};

}  // namespace now
