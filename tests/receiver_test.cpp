// SPDX-License-Identifier: GPL-2.0-or-later
// docs/WIRE.md §7: every drop rule, epoch adoption, duplicates, the Retry bit,
// and the receipt's heard_ago.
#include <vector>

#include "check.h"
#include "now/receiver.h"

using namespace now;

static const uint16_t kId = 0x1234;

static std::vector<uint8_t> data(uint32_t epoch, uint32_t counter, bool video = true, bool retry = false,
                                 size_t len = 100, bool trial = false) {
  LinkHeader h;
  h.type = kTypeData;
  h.flags = uint8_t((video ? kFlagVideo : 0) | (trial ? kFlagTrial : 0));
  h.epoch = epoch;
  h.counter = counter;
  std::vector<uint8_t> p(len, 0x5A);
  auto f = build_mpdu(trial ? group_addr(kId) : node_addr(kId, 1), node_addr(kId, 0), link_addr(kId), h, p.data(),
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
    v = feed(rx, data(0xAAAA, 3, false));
    CHECK(v.kind == Verdict::Kind::Deliver && !v.peer_restarted && !v.video);
    // A duplicate (hardware-ARQ copy of an ACK that was lost) is dropped.
    v = feed(rx, data(0xAAAA, 3, false, true));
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
    CHECK(r.heard_ago == 0 && r.trials == 0 && r.unique == 4);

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
    CHECK(feed(rx, data(0, 1)).drop == Drop::Malformed);                         // epoch 0
    CHECK(rx.on_frame(f.data(), kHdrsLen).drop == Drop::Malformed);              // empty DATA
    CHECK(feed(rx, data(0xAAAA, 1, true, false, kMaxPayload + 1)).drop == Drop::Malformed);
    bad = f;
    bad[25] = 0x22;  // type 2
    CHECK(feed(rx, bad).drop == Drop::Malformed);
    auto rc = receipt(0xAAAA, 1, Receipt{});
    rc.push_back(0);
    CHECK(feed(rx, rc).drop == Drop::Malformed);  // receipt not exactly 24
    CHECK(rx.drops(Drop::Foreign) == 6 && rx.drops(Drop::BadMagic) == 2 && rx.drops(Drop::Malformed) == 5);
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

  // heard_ago saturates at 255.
  {
    Receiver rx(kId, 1);
    feed(rx, data(0xAAAA, 1));
    rx.make_receipt();
    Receipt r;
    for (int i = 0; i < 300; i++) r = rx.make_receipt();
    CHECK(r.heard_ago == 255);
  }
  return check_done("receiver");
}
