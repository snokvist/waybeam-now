// SPDX-License-Identifier: GPL-2.0-only
// docs/WIRE.md §7: every drop rule, epoch adoption, duplicates, the Retry bit,
// the receipt's heard_ago, and the control tag and replay rules (D29).
#include <vector>

#include "check.h"
#include "now/receiver.h"

using namespace now;

static const uint16_t kId = 0x1234;

static std::vector<uint8_t> data(uint32_t epoch, uint32_t counter, bool video = true, bool retry = false,
                                 size_t len = 100, bool trial = false, bool group = false) {
  LinkHeader h;
  h.type = kTypeData;
  h.flags = uint8_t((video ? kFlagVideo : 0) | (trial ? kFlagTrial : 0));
  h.epoch = epoch;
  h.counter = counter;
  std::vector<uint8_t> p(len, 0x5A);
  auto f = build_mpdu(trial || group ? group_addr(kId) : node_addr(kId, 1), node_addr(kId, 0), link_addr(kId), h, p.data(),
                      p.size());
  if (retry) f[1] |= kFcRetry;
  return f;
}

static std::vector<uint8_t> receipt(uint32_t epoch, uint32_t seq, const Receipt& r) {
  LinkHeader h;
  h.type = kTypeReceipt;
  h.epoch = epoch;
  h.counter = seq;
  uint8_t b[kReceiptLen];
  encode_receipt(r, b);
  return build_mpdu(group_addr(kId), node_addr(kId, 0), link_addr(kId), h, b, sizeof b);
}

static Verdict feed(Receiver& rx, const std::vector<uint8_t>& f) { return rx.on_frame(f.data(), f.size()); }

int main() {
  // Role 1 receives from role 0.
  {
    Receiver rx(kId, 1);
    Receipt r0 = rx.make_receipt();
    CHECK(r0.peer_epoch == 0 && r0.heard_ago == 255 && r0.highest == 0);

    auto v = feed(rx, data(0xAAAA, 1));
    CHECK(v.kind == Verdict::Kind::Deliver && v.peer_restarted && v.video && v.payload_len == 100);
    v = feed(rx, data(0xAAAA, 3));
    CHECK(v.kind == Verdict::Kind::Deliver && !v.peer_restarted && v.video);
    // A duplicate (hardware-ARQ copy of an ACK that was lost) is dropped.
    v = feed(rx, data(0xAAAA, 3, true, true));
    CHECK(v.kind == Verdict::Kind::Drop && v.drop == Drop::Duplicate && v.retry_bit);
    // An older counter too.
    v = feed(rx, data(0xAAAA, 2));
    CHECK(v.kind == Verdict::Kind::Drop && v.drop == Drop::Duplicate);
    // Retry counted only when the first delivered copy carries it.
    v = feed(rx, data(0xAAAA, 4, true, true));
    CHECK(v.kind == Verdict::Kind::Deliver && v.retry_bit);
    CHECK(rx.highest() == 4 && rx.unique() == 3 && rx.retried() == 1);

    Receipt r = rx.make_receipt();
    CHECK(r.peer_epoch == 0xAAAA && r.highest == 4 && r.unique == 3 && r.retried == 1 && r.heard_ago == 0);
    r = rx.make_receipt();
    CHECK(r.heard_ago == 1);
    r = rx.make_receipt();
    CHECK(r.heard_ago == 2);
    // The trial flag is reserved (WIRE §3): a flagged frame is plain DATA,
    // and `trials` is sent as 0.
    v = feed(rx, data(0xAAAA, 5, true, false, 100, true));
    CHECK(v.kind == Verdict::Kind::Deliver);
    v = feed(rx, data(0xAAAA, 5, true, false, 100, true));
    CHECK(v.kind == Verdict::Kind::Drop && v.drop == Drop::Duplicate);
    r = rx.make_receipt();
    CHECK(r.heard_ago == 0 && r.ctl_nonce == 0 && r.unique == 4);  // no PSK: nonce 0

    // Epoch change: the peer restarted. Counters reset; counter 1 is new again.
    v = feed(rx, data(0xBBBB, 1));
    CHECK(v.kind == Verdict::Kind::Deliver && v.peer_restarted);
    CHECK(rx.highest() == 1 && rx.unique() == 1 && rx.retried() == 0 && rx.peer_epoch() == 0xBBBB);

    // Receipts: sequence must rise; a duplicate still counts as heard.
    Receipt in;
    in.peer_epoch = 0x1111;
    in.highest = 9;
    v = feed(rx, receipt(0xBBBB, 1, in));
    CHECK(v.kind == Verdict::Kind::Receipt && v.receipt.highest == 9 && v.receipt.peer_epoch == 0x1111);
    v = feed(rx, receipt(0xBBBB, 1, in));
    CHECK(v.kind == Verdict::Kind::Drop && v.drop == Drop::StaleReceipt);
    v = feed(rx, receipt(0xBBBB, 2, in));
    CHECK(v.kind == Verdict::Kind::Receipt);
  }

  // §7.1–7.3 drops.
  {
    Receiver rx(kId, 1);
    auto f = data(0xAAAA, 1);
    auto bad = f;
    bad[0] = 0x88;  // QoS data
    CHECK(feed(rx, bad).drop == Drop::Foreign);
    bad = f;
    bad[1] = 0x01;  // ToDS
    CHECK(feed(rx, bad).drop == Drop::Foreign);
    bad = f;
    bad[21] = 0x00;  // addr3 not the link address
    CHECK(feed(rx, bad).drop == Drop::Foreign);
    bad = f;
    bad[15] = 0x01;  // addr2 = ourselves, not the peer
    CHECK(feed(rx, bad).drop == Drop::Foreign);
    bad = f;
    bad[9] = 0x00;  // addr1 = the peer's address, not ours or the group
    CHECK(feed(rx, bad).drop == Drop::Foreign);
    CHECK(rx.on_frame(f.data(), kHdrsLen - 1).drop == Drop::Foreign);
    bad = f;
    bad[24] = 0x4F;
    CHECK(feed(rx, bad).drop == Drop::BadMagic);
    bad = f;
    bad[25] = 0x10;  // version 1: a v1 sender is dropped
    CHECK(feed(rx, bad).drop == Drop::BadMagic);
    bad[25] = 0x20;  // and a v2 one
    CHECK(feed(rx, bad).drop == Drop::BadMagic);
    CHECK(feed(rx, data(0, 1)).drop == Drop::Malformed);                         // epoch 0
    CHECK(rx.on_frame(f.data(), kHdrsLen).drop == Drop::Malformed);              // empty DATA
    CHECK(feed(rx, data(0xAAAA, 1, true, false, kMaxPayload + 1)).drop == Drop::Malformed);
    bad = f;
    bad[25] = 0x32;  // type 2
    CHECK(feed(rx, bad).drop == Drop::Malformed);
    auto rc = receipt(0xAAAA, 1, Receipt{});
    rc.push_back(0);
    CHECK(feed(rx, rc).drop == Drop::Malformed);  // receipt not exactly 24
    CHECK(rx.drops(Drop::Foreign) == 6 && rx.drops(Drop::BadMagic) == 3 && rx.drops(Drop::Malformed) == 5);
    // None of those adopted an epoch or counted as heard.
    CHECK(!rx.has_peer() && rx.make_receipt().heard_ago == 255);
    CHECK(feed(rx, data(0xAAAA, 1, true, false, kMaxPayload)).kind == Verdict::Kind::Deliver);
  }

  // §7.4 resets the receipt sequence too: a restarted peer's receipt 1 is
  // accepted after receipts up to 5 from its previous epoch.
  {
    Receiver rx(kId, 1);
    for (uint32_t q = 1; q <= 5; q++) CHECK(feed(rx, receipt(0xAAAA, q, Receipt{})).kind == Verdict::Kind::Receipt);
    auto v = feed(rx, receipt(0xBBBB, 1, Receipt{}));
    CHECK(v.kind == Verdict::Kind::Receipt && v.peer_restarted);
  }

  // "Heard" is any frame past steps 1–4: an interval with only a duplicate in
  // it still reports heard_ago 0.
  {
    Receiver rx(kId, 1);
    feed(rx, data(0xAAAA, 1));
    CHECK(rx.make_receipt().heard_ago == 0);
    CHECK(rx.make_receipt().heard_ago == 1);
    CHECK(feed(rx, data(0xAAAA, 1, true, true)).drop == Drop::Duplicate);
    CHECK(rx.make_receipt().heard_ago == 0);
    // ...and a frame dropped at steps 1–3 does not.
    auto bad = data(0xAAAA, 2);
    bad[24] = 0;
    feed(rx, bad);
    CHECK(rx.make_receipt().heard_ago == 1);
  }

  // D29: control needs the PSK, a tag that verifies against this end's
  // nonce, and the control replay state, which only verified frames move.
  {
    Psk k{};
    for (int i = 0; i < 16; i++) k[i] = uint8_t(0xA0 + i);
    const uint32_t nonce = 0x0BADF00D;
    auto ctl = [&](uint32_t epoch, uint32_t counter, uint32_t tag_nonce, const Psk& key, size_t len = 20) {
      auto f = data(epoch, counter, false, false, len);
      append_control_tag(key, tag_nonce, &f);
      return f;
    };
    // An end without a PSK takes no control at all.
    {
      Receiver rx(kId, 1);
      CHECK(feed(rx, ctl(0xAAAA, 1, nonce, k)).drop == Drop::NoKey);
      CHECK(rx.make_receipt().ctl_nonce == 0);
    }
    Receiver rx(kId, 1, k, nonce);
    CHECK(rx.make_receipt().ctl_nonce == nonce);
    auto v = feed(rx, ctl(0xAAAA, 1, nonce, k));
    CHECK(v.kind == Verdict::Kind::Deliver && !v.video && v.payload_len == 20);  // the tag is not delivered
    CHECK(rx.highest() == 1 && rx.unique() == 1);  // control counts in the receipt statistics
    // Wrong key, wrong nonce, a flipped payload byte: dropped, counted.
    Psk k2 = k;
    k2[0] ^= 1;
    CHECK(feed(rx, ctl(0xAAAA, 2, nonce, k2)).drop == Drop::BadTag);
    CHECK(feed(rx, ctl(0xAAAA, 2, nonce + 1, k)).drop == Drop::BadTag);
    auto f = ctl(0xAAAA, 2, nonce, k);
    f[kHdrsLen + 3] ^= 0x01;
    CHECK(feed(rx, f).drop == Drop::BadTag);
    CHECK(rx.drops(Drop::BadTag) == 3);
    // Too short to hold a tag and a byte.
    CHECK(feed(rx, data(0xAAAA, 2, false, false, kTagLen)).drop == Drop::Malformed);
    // A recorded frame replayed in the same epoch is a duplicate.
    const auto rec = ctl(0xAAAA, 2, nonce, k);
    CHECK(feed(rx, rec).kind == Verdict::Kind::Deliver);
    CHECK(feed(rx, rec).drop == Drop::Duplicate);
    // A forged untagged video frame flips the peer epoch and clears the shared
    // counters (§7.4)...
    CHECK(feed(rx, data(0xEEEE, 0x7FFFFFFF)).peer_restarted);
    // ...but not the control replay state: the recording still does not pass.
    v = feed(rx, rec);
    CHECK(v.peer_restarted && v.drop == Drop::Duplicate);
    // The peer restarts (epoch 0xBBBB): its first verified control frame is
    // not delivered, and this end moves to the next nonce, so every frame
    // tagged under the old one is dead.
    const uint32_t n1 = next_nonce(k, nonce, 0xBBBB);
    v = feed(rx, ctl(0xBBBB, 1, nonce, k));
    CHECK(v.drop == Drop::NewControlEpoch && rx.nonce() == n1);
    CHECK(n1 != nonce && n1 != nonce + 1 && n1 != 0);  // derived under the key, not counted
    CHECK(rx.make_receipt().ctl_nonce == n1);
    CHECK(feed(rx, ctl(0xBBBB, 2, nonce, k)).drop == Drop::BadTag);
    CHECK(feed(rx, ctl(0xAAAA, 9, nonce, k)).drop == Drop::BadTag);  // a recording of the old epoch
    // The restarted peer, once it has the new nonce from a receipt, gets through.
    CHECK(feed(rx, ctl(0xBBBB, 3, n1, k)).kind == Verdict::Kind::Deliver);
    CHECK(rx.drops(Drop::NewControlEpoch) == 1);
    // The harvest (review of 5759682): forged receipts announced guessed
    // nonces to the old sender (epoch 0xAAAA), which tagged live frames under
    // them. None matches a derived nonce, so after the restart none verifies,
    // and none can push the receiver back onto the old epoch.
    for (uint32_t guess : {nonce + 1, nonce + 2, n1 + 1})
      for (uint32_t c = 20; c < 23; c++) CHECK(feed(rx, ctl(0xAAAA, c, guess, k)).drop == Drop::BadTag);
    CHECK(rx.nonce() == n1 && feed(rx, ctl(0xBBBB, 4, n1, k)).kind == Verdict::Kind::Deliver);
    // A different key derives a different next nonce.
    Psk k3 = k;
    k3[5] ^= 0x80;
    CHECK(next_nonce(k3, nonce, 0xBBBB) != n1);
  }

  // D29, exhaustive: every single-byte corruption and every truncation of a
  // tagged control frame. What may still deliver: the bytes outside the tag
  // (duration, sequence control, and frame-control bits other than
  // ToDS/FromDS, which §7.1 does not check and the chip may set), and a
  // flipped video bit, which makes it an open video frame (D28) carrying the
  // control bytes as video, which anyone could send anyway. Nothing else does,
  // and no reject moves the control state (the intact frame still delivers).
  {
    Psk k{};
    for (int i = 0; i < 16; i++) k[i] = uint8_t(0x30 + 7 * i);
    const uint32_t nonce = 0x13572468;
    auto good = data(0xCAFE, 7, false, false, 33);
    append_control_tag(k, nonce, &good);
    int wrong = 0, cases = 0;
    for (size_t i = 0; i < good.size(); i++)
      for (uint8_t mask : {uint8_t(0x01), uint8_t(0x08), uint8_t(0x80), uint8_t(0xFF)}) {
        Receiver rx(kId, 1, k, nonce);
        auto f = good;
        f[i] ^= mask;
        const bool outside = i == 2 || i == 3 || i == 22 || i == 23 || (i == 1 && !(mask & 0x03)) ||
                             (i == kDot11Len + 2 && (mask & kFlagVideo));
        const bool delivered = feed(rx, f).kind == Verdict::Kind::Deliver;
        wrong += delivered != outside;
        if (!delivered) wrong += feed(rx, good).kind != Verdict::Kind::Deliver;
        cases++;
      }
    for (size_t n = 0; n < good.size(); n++) {
      Receiver rx(kId, 1, k, nonce);
      wrong += rx.on_frame(good.data(), n).kind == Verdict::Kind::Deliver;
      wrong += feed(rx, good).kind != Verdict::Kind::Deliver;
      cases++;
    }
    CHECK(cases > 300 && wrong == 0);
  }

  // D32: RC frames are control on their own counter. They replay-check
  // against it, never touch the receipt statistics, count gaps as lost
  // (not across a start or a nonce move), and follow the control epoch.
  {
    Psk k{};
    for (int i = 0; i < 16; i++) k[i] = uint8_t(0x55 ^ i);
    const uint32_t nonce = 0x2468ACE1;
    auto rcf = [&](uint32_t epoch, uint32_t counter, uint32_t n = 0) {
      LinkHeader h;
      h.type = kTypeData;
      h.flags = kFlagRc;
      h.epoch = epoch;
      h.counter = counter;
      const uint8_t pay[] = {0xC8, 0x18, 0x16, 0x00};
      auto f = build_mpdu(group_addr(kId), node_addr(kId, 0), link_addr(kId), h, pay, sizeof pay);
      append_control_tag(k, n ? n : nonce, &f);
      return f;
    };
    auto ctlf = [&](uint32_t epoch, uint32_t counter) {
      auto f = data(epoch, counter, false, false, 20);
      append_control_tag(k, nonce, &f);
      return f;
    };
    Receiver rx(kId, 1, k, nonce);
    CHECK(feed(rx, data(0xAAAA, 10)).kind == Verdict::Kind::Deliver);  // video counter 10
    const auto first = rcf(0xAAAA, 500);  // the payload points into it
    auto v = feed(rx, first);  // a long-running sender: no "lost" before the first
    CHECK(v.kind == Verdict::Kind::Deliver && v.rc && !v.video && v.payload_len == 4 && v.payload[2] == 0x16);
    CHECK(!v.blind);  // the RC slot always goes to the group address: not blind (D23)
    CHECK(rx.rc_delivered() == 1 && rx.rc_lost() == 0);
    CHECK(rx.highest() == 10 && rx.unique() == 1);  // RC is not in the receipt statistics
    CHECK(feed(rx, rcf(0xAAAA, 500)).drop == Drop::Duplicate);
    CHECK(feed(rx, rcf(0xAAAA, 499)).drop == Drop::Duplicate);
    CHECK(feed(rx, rcf(0xAAAA, 503)).kind == Verdict::Kind::Deliver && rx.rc_lost() == 2);
    // Control and RC counters are separate: control counter 11 after RC 503.
    CHECK(feed(rx, ctlf(0xAAAA, 11)).kind == Verdict::Kind::Deliver);
    CHECK(feed(rx, rcf(0xAAAA, 504)).kind == Verdict::Kind::Deliver && rx.rc_lost() == 2);
    CHECK(feed(rx, rcf(0xAAAA, 505, nonce ^ 1)).drop == Drop::BadTag);
    // A restarted sender's first RC moves the nonce; its counter restarts and
    // the next one is not counted as hundreds lost.
    CHECK(feed(rx, rcf(0xBBBB, 1)).drop == Drop::NewControlEpoch);
    const uint32_t n1 = rx.nonce();
    CHECK(feed(rx, rcf(0xBBBB, 2, n1)).kind == Verdict::Kind::Deliver && rx.rc_lost() == 2);
    CHECK(rx.rc_delivered() == 4);
  }
  // ear_only counts video: a control frame the ear hears first (the acker's
  // copy then a control duplicate) is not the ear's alone.
  {
    Psk k;
    for (int i = 0; i < 16; i++) k[i] = uint8_t(0x55 ^ i);
    const uint32_t nonce = 0x2468ACE1;
    Receiver rx(kId, 1, k, nonce);
    auto c = data(0xAAAA, 5, false, false, 20);
    append_control_tag(k, nonce, &c);
    feed(rx, data(0xAAAA, 4));
    rx.on_frame(c.data(), c.size(), false);  // the ear's control copy first
    CHECK(feed(rx, c).drop == Drop::Duplicate);  // the acker's
    feed(rx, data(0xAAAA, 200));
    CHECK(rx.ear_only() == 0);
  }

  // heard_ago saturates at 255.
  {
    Receiver rx(kId, 1);
    feed(rx, data(0xAAAA, 1));
    rx.make_receipt();
    Receipt r;
    for (int i = 0; i < 300; i++) r = rx.make_receipt();
    CHECK(r.heard_ago == 255);
  }
  // An ear (D35): its frames deliver and count, but never mark the
  // peer heard; the ACKing adapter's do.
  {
    Receiver rx(kId, 1);
    auto f = data(0xAAAA, 1);
    CHECK(rx.on_frame(f.data(), f.size(), false).kind == Verdict::Kind::Deliver);
    CHECK(rx.highest() == 1 && rx.unique() == 1);
    Receipt r = rx.make_receipt();
    CHECK(r.peer_epoch == 0xAAAA && r.highest == 1 && r.heard_ago == 255);  // never heard by the acker
    CHECK(rx.make_receipt().heard_ago == 255);  // nor counting up from 1: no false up edge (D35)
    f = data(0xAAAA, 2);
    CHECK(rx.on_frame(f.data(), f.size(), true).kind == Verdict::Kind::Deliver);
    CHECK(rx.make_receipt().heard_ago == 0);
    // The acker's own copy of the ear's frame: a duplicate, and it marks heard.
    f = data(0xAAAA, 2);
    CHECK(rx.on_frame(f.data(), f.size(), false).drop == Drop::Duplicate);
    CHECK(rx.make_receipt().heard_ago != 0);
  }

  // late: a video counter first heard below `highest` (two adapters out of
  // order) is delivered at once and counted; a copy of one already heard is
  // a duplicate; one 64 or more behind is too old to tell.
  {
    Receiver rx(kId, 1);
    auto f = data(0xAAAA, 1);
    rx.on_frame(f.data(), f.size(), false);  // an ear is heard
    feed(rx, data(0xAAAA, 3));  // 2 missed by this adapter
    CHECK(feed(rx, data(0xAAAA, 3, true, true)).drop == Drop::Duplicate && rx.late() == 0);  // a retry copy
    auto v = feed(rx, data(0xAAAA, 2));  // the other adapter's copy, after 3
    CHECK(v.kind == Verdict::Kind::Deliver && v.video && rx.late() == 1 && rx.unique() == 3 && rx.highest() == 3);
    CHECK(feed(rx, data(0xAAAA, 2)).drop == Drop::Duplicate && rx.late() == 1);  // once
    feed(rx, data(0xAAAA, 100));
    CHECK(feed(rx, data(0xAAAA, 99)).kind == Verdict::Kind::Deliver && rx.late() == 2);
    CHECK(feed(rx, data(0xAAAA, 36)).drop == Drop::Duplicate && rx.late() == 2);  // 64 behind
    feed(rx, data(0xBBBB, 5));  // a restarted sender: a new window
    CHECK(feed(rx, data(0xBBBB, 4)).kind == Verdict::Kind::Deliver && rx.late() == 3);
  }
  // retried with an ear: the acker's first copy decides, as without an ear.
  // The ear's first airing and the acker's retry of it: one retried; the
  // acker's own copies after its first, and the ear's retries: none.
  {
    Receiver rx(kId, 1);
    auto in = [&rx](uint32_t c, bool acker, bool retry) {
      auto f = data(0xAAAA, c, true, retry);
      return rx.on_frame(f.data(), f.size(), acker);
    };
    in(1, true, false);
    in(2, false, false);  // the ear first, no Retry bit
    CHECK(in(2, true, true).drop == Drop::Duplicate && rx.retried() == 1 && rx.unique() == 2);
    in(2, true, true);  // the acker again: not its first copy
    in(3, false, true);  // the ear's retry: the acker never heard 3
    CHECK(rx.retried() == 1 && rx.unique() == 3);
    in(4, true, true);  // the acker's fresh retry, as before
    in(4, false, true);
    CHECK(rx.retried() == 2 && rx.unique() == 4 && rx.retried() <= rx.unique());
  }

  // ear_only: counters the ear heard and the acker never did, counted as
  // they fall 64 behind `highest` (or at a sender restart).
  {
    Receiver rx(kId, 1);
    auto in = [&rx](uint32_t c, bool acker, uint32_t epoch = 0xAAAA) {
      auto f = data(epoch, c);
      return rx.on_frame(f.data(), f.size(), acker);
    };
    in(9, true);
    in(10, false);  // the ear first; the acker's copy after: not the ear's alone
    in(11, false);  // the ear only
    in(12, true);
    CHECK(in(10, true).drop == Drop::Duplicate && rx.late() == 0);
    in(74, true);  // 10 is 64 behind and slides out (the acker heard it); 11 is 63 behind
    CHECK(rx.ear_only() == 0);
    in(75, true);  // now 11
    CHECK(rx.ear_only() == 1);
    for (uint32_t c = 76; c <= 200; c++) in(c, true), in(c, false);  // both hear everything
    CHECK(rx.ear_only() == 1 && rx.late() == 0);
    in(201, false);
    in(1, true, 0xBBBB);  // a restarted sender: 201 was the ear's alone
    CHECK(rx.ear_only() == 2);
  }
  // acker_top: the ACKing adapter's highest video counter, its duplicates too.
  {
    Receiver rx(kId, 1);
    auto in = [&rx](uint32_t c, bool acker, uint32_t epoch = 0xAAAA) {
      auto f = data(epoch, c);
      return rx.on_frame(f.data(), f.size(), acker);
    };
    in(5, true);
    in(6, false);
    in(7, false);  // the ear is ahead
    CHECK(rx.acker_top() == 5);
    CHECK(in(6, true).drop == Drop::Duplicate && rx.acker_top() == 6);
    in(1, true, 0xBBBB);  // a restarted sender starts over
    CHECK(rx.acker_top() == 1);
  }
  // D23: DATA to the group address is the peer sending blind; to this end's
  // address it is not; the RC slot always goes there and is not.
  {
    Receiver rx(kId, 1);
    CHECK(!feed(rx, data(0xAAAA, 1)).blind);
    Verdict v = feed(rx, data(0xAAAA, 2, true, false, 100, false, true));
    CHECK(v.kind == Verdict::Kind::Deliver && v.blind);
    v = feed(rx, data(0xAAAA, 2, true, false, 100, false, true));  // a duplicate still says so
    CHECK(v.kind == Verdict::Kind::Drop && v.blind);
    CHECK(feed(rx, data(0xAAAA, 3, false, false, 100, false, true)).blind);  // control too
  }
  // §7.8: a forged video frame far ahead. The peer's own frames, a run of them,
  // take `highest` back, and what the receipts say stays believable (WIRE §8).
  for (const uint32_t top : {0xFFFFFFFFu, 100000u}) {
    Receiver rx(kId, 1);
    uint32_t c = 1;
    for (; c <= 100; c++) feed(rx, data(0xAAAA, c, true, true));
    CHECK(feed(rx, data(0xAAAA, top)).kind == Verdict::Kind::Deliver && rx.highest() == top);
    uint32_t lost = 0;
    Verdict v;
    for (;; c++, lost++) {
      if (lost % 3 == 0) feed(rx, data(0xAAAA, c - 1, true, true));  // resends do not disturb it (the first is of the run)
      if ((v = feed(rx, data(0xAAAA, c))).kind == Verdict::Kind::Deliver || lost > 1000) break;
    }
    CHECK(lost == Receiver::kDataRun - 2 && v.resynced && !v.peer_restarted && rx.highest() == c);
    CHECK(rx.unique() == 102 && rx.retried() == 100 && rx.acker_top() == c);
    CHECK(feed(rx, data(0xAAAA, c)).drop == Drop::Duplicate);
    v = feed(rx, data(0xAAAA, c + 1));
    CHECK(v.kind == Verdict::Kind::Deliver && !v.resynced);
  }
  // Two forged ones, the second just under the first; and many, each new.
  {
    Receiver rx(kId, 1);
    for (uint32_t c = 1; c <= 10; c++) feed(rx, data(0xAAAA, c));
    feed(rx, data(0xAAAA, 0xFFFFFFFF));
    feed(rx, data(0xAAAA, 0xFFFFFF00));
    for (uint32_t c = 11; c < 11 + Receiver::kDataRun; c++) feed(rx, data(0xAAAA, c));
    CHECK(rx.highest() == 10 + Receiver::kDataRun);
    for (uint32_t k = 0; k < 500; k++) feed(rx, data(0xAAAA, 1000000 + k, true, true));
    for (uint32_t c = 100; c < 100 + Receiver::kDataRun; c++) feed(rx, data(0xAAAA, c));
    CHECK(rx.highest() == 99 + Receiver::kDataRun && rx.unique() <= rx.highest() && rx.retried() <= rx.unique());
  }
  // No resync: near below (it catches up by itself), an ear's lag, and old
  // frames sent again between the peer's own.
  {
    Receiver rx(kId, 1);
    for (uint32_t c = 1; c <= 500; c++) feed(rx, data(0xAAAA, c));
    for (uint32_t c = 437; c < 500; c++) CHECK(feed(rx, data(0xAAAA, c)).drop == Drop::Duplicate);
    for (uint32_t c = 1; c < 400; c++) {
      const auto f = data(0xAAAA, c);
      CHECK(rx.on_frame(f.data(), f.size(), false).drop == Drop::Duplicate);
    }
    for (uint32_t c = 1; c < 400; c++) {
      CHECK(feed(rx, data(0xAAAA, c)).drop == Drop::Duplicate);
      if (c % 20 == 0) feed(rx, data(0xAAAA, 500 + c / 20));
    }
    CHECK(rx.highest() == 519);
  }
  // With an ear (D35). The acker stalls while the ear goes on, and its backlog
  // comes at once: `highest` is real, nothing is delivered twice.
  for (const uint32_t stall : {60u, 100u, 200u, 1000u}) {
    Receiver rx(kId, 1);
    auto in = [&rx](uint32_t c, bool acker, bool retry = false) {
      const auto f = data(0xAAAA, c, true, retry);
      const Verdict v = rx.on_frame(f.data(), f.size(), acker);
      CHECK(!v.resynced);
      return v.kind == Verdict::Kind::Deliver;
    };
    uint32_t got = 0;
    for (uint32_t c = 1; c <= 200; c++) got += in(c, true) + in(c, false);
    for (uint32_t c = 201; c <= 200 + stall; c++) got += in(c, false);
    for (uint32_t c = 201; c <= 200 + stall; c++) got += in(c, true);
    CHECK(got == 200 + stall && rx.unique() == got && rx.highest() == got);
  }
  // An outage at both, and the ear is the first past it: the acker's last few
  // from before are old, not a run.
  {
    Receiver rx(kId, 1);
    auto in = [&rx](uint32_t c, bool acker) {
      const auto f = data(0xAAAA, c);
      return rx.on_frame(f.data(), f.size(), acker);
    };
    for (uint32_t c = 1; c <= 500; c++) in(c, false), in(c, true);
    in(3000, false);
    for (uint32_t c = 501; c < 501 + Receiver::kDataRun - 1; c++) CHECK(in(c, true).drop == Drop::Duplicate);
    CHECK(in(3000, true).drop == Drop::Duplicate && rx.highest() == 3000);
  }
  // Only the ear hears the peer, and the forged frame; or both hear a burst of
  // forged ones and the ear lags a little after: what the receipts say must stay
  // believable (unique <= highest, retried <= unique).
  {
    Receiver rx(kId, 1);
    uint32_t got = 0;
    auto in = [&](uint32_t c, bool acker) {
      const auto f = data(0xAAAA, c, true, true);
      got += rx.on_frame(f.data(), f.size(), acker).kind == Verdict::Kind::Deliver;
      CHECK(rx.unique() <= rx.highest() && rx.retried() <= rx.unique());
    };
    for (uint32_t c = 1; c <= 100; c++) in(c, false);
    in(0xFFFFFFFF, false);
    in(0xFFFFFFFF, true);
    for (uint32_t c = 101; c <= 1100; c++) in(c, false);
    CHECK(got == 1101 - (Receiver::kDataRun - 1));
    for (const uint32_t lag : {1u, 2u, 5u}) {
      const uint32_t c0 = rx.highest();
      for (uint32_t k = 0; k < 100; k++) in(5000000 + k, true), in(5000000 + k, false);
      for (uint32_t c = c0 + 1; c <= c0 + 2000; c++) {
        in(c, true);
        if (c - c0 > lag) in(c - lag, false);
      }
      CHECK(rx.highest() == c0 + 2000);
    }
  }
  // A forged receipt far ahead: the peer's own are taken again after a few.
  {
    Receiver rx(kId, 1);
    Receipt in;
    uint32_t q = 1;
    for (; q <= 50; q++) CHECK(feed(rx, receipt(0xAAAA, q, in)).kind == Verdict::Kind::Receipt);
    CHECK(feed(rx, receipt(0xAAAA, 0xFFFFFFFF, in)).kind == Verdict::Kind::Receipt);
    uint32_t lost = 0;
    while (feed(rx, receipt(0xAAAA, q++, in)).kind != Verdict::Kind::Receipt && lost < 1000) lost++;
    CHECK(lost == Receiver::kReceiptRun - 1);
    CHECK(feed(rx, receipt(0xAAAA, q, in)).kind == Verdict::Kind::Receipt);
    CHECK(feed(rx, receipt(0xAAAA, q, in)).drop == Drop::StaleReceipt);
    // Just ahead: no resync, the sequence catches up.
    CHECK(feed(rx, receipt(0xAAAA, q + 20, in)).kind == Verdict::Kind::Receipt);
    for (uint32_t k = 1; k <= 20; k++) CHECK(feed(rx, receipt(0xAAAA, q + k, in)).drop == Drop::StaleReceipt);
    CHECK(feed(rx, receipt(0xAAAA, q + 21, in)).kind == Verdict::Kind::Receipt);
  }
  return check_done("receiver");
}
