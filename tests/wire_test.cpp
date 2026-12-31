// SPDX-License-Identifier: GPL-2.0-only
// docs/WIRE.md §10 and §12: the byte examples, encoded and decoded exactly, and the
// control tag's SipHash-2-4 against its 64 reference vectors.
#include <cstring>
#include <vector>

#include "check.h"
#include "now/report.h"
#include "now/wire.h"

using namespace now;

static bool eq(const std::vector<uint8_t>& a, std::initializer_list<int> b) {
  if (a.size() != b.size()) return false;
  size_t i = 0;
  for (int v : b)
    if (a[i++] != uint8_t(v)) return false;
  return true;
}

int main() {
  const uint16_t id = 0x1234;

  // Addresses (§1).
  CHECK((node_addr(id, 1) == Mac{0x02, 0x57, 0x4E, 0x12, 0x34, 0x01}));
  CHECK((group_addr(id) == Mac{0x03, 0x57, 0x4E, 0x12, 0x34, 0xFF}));
  CHECK((link_addr(id) == Mac{0x02, 0x57, 0x4E, 0x12, 0x34, 0xFF}));
  CHECK(is_group(group_addr(id)) && !is_group(node_addr(id, 0)) && !is_group(link_addr(id)));

  // Video DATA from role 0, epoch 0xA1B2C3D4, counter 7: headers only.
  {
    LinkHeader h;
    h.type = kTypeData;
    h.flags = kFlagVideo;
    h.epoch = 0xA1B2C3D4;
    h.counter = 7;
    std::vector<uint8_t> f(kHdrsLen);
    encode_headers(node_addr(id, 1), node_addr(id, 0), link_addr(id), h, f.data());
    CHECK(eq(f, {0x08, 0x00, 0x00, 0x00, 0x02, 0x57, 0x4E, 0x12, 0x34, 0x01, 0x02, 0x57, 0x4E, 0x12, 0x34, 0x00,
                 0x02, 0x57, 0x4E, 0x12, 0x34, 0xFF, 0x00, 0x00, 0x4E, 0x30, 0x01, 0x00, 0xD4, 0xC3, 0xB2, 0xA1,
                 0x07, 0x00, 0x00, 0x00}));
    std::vector<uint8_t> m = f;
    m.push_back(0xAB);
    auto v = view_mpdu(m.data(), m.size());
    CHECK(v.has_value());
    CHECK(v->hdr.magic == kMagic && v->hdr.version == 3 && v->hdr.type == kTypeData);
    CHECK(v->hdr.flags == kFlagVideo && v->hdr.epoch == 0xA1B2C3D4 && v->hdr.counter == 7);
    CHECK(v->payload_len == 1 && v->payload[0] == 0xAB && !v->retry());
    m[1] |= kFcRetry;
    CHECK(view_mpdu(m.data(), m.size())->retry());
    CHECK(!view_mpdu(m.data(), kHdrsLen - 1).has_value());
  }

  // The receipt role 1 sends back: epoch 0x01020304, sequence 3.
  {
    LinkHeader h;
    h.type = kTypeReceipt;
    h.epoch = 0x01020304;
    h.counter = 3;
    Receipt r;
    r.peer_epoch = 0xA1B2C3D4;
    r.highest = 7;
    r.unique = 6;
    r.retried = 1;
    r.ctl_nonce = 0x11223344;
    r.heard_ago = 0;
    Psk k{};  // 00 01 02 ... 0F (WIRE §10)
    for (int i = 0; i < 16; i++) k[i] = uint8_t(i);
    r.key_check = key_check(k, r.ctl_nonce);
    uint8_t body[kReceiptLen];
    encode_receipt(r, body);
    auto f = build_mpdu(group_addr(id), node_addr(id, 1), link_addr(id), h, body, sizeof body);
    CHECK(eq(f, {0x08, 0x00, 0x00, 0x00, 0x03, 0x57, 0x4E, 0x12, 0x34, 0xFF, 0x02, 0x57, 0x4E, 0x12, 0x34, 0x01,
                 0x02, 0x57, 0x4E, 0x12, 0x34, 0xFF, 0x00, 0x00, 0x4E, 0x31, 0x00, 0x00, 0x04, 0x03, 0x02, 0x01,
                 0x03, 0x00, 0x00, 0x00, 0xD4, 0xC3, 0xB2, 0xA1, 0x07, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00,
                 0x01, 0x00, 0x00, 0x00, 0x44, 0x33, 0x22, 0x11, 0x00, 0x2B, 0x7A, 0x4D}));
    CHECK(f.size() + kFcsLen == 64);  // "On the air it is 64 bytes with the FCS"
    auto d = decode_receipt(f.data() + kHdrsLen, kReceiptLen);
    CHECK(d && d->peer_epoch == 0xA1B2C3D4 && d->highest == 7 && d->unique == 6 && d->retried == 1);
    CHECK(d && d->ctl_nonce == 0x11223344 && d->heard_ago == 0 && d->key_check == 0x4D7A2B);
    CHECK(!decode_receipt(f.data() + kHdrsLen, kReceiptLen - 1));
  }

  // D34: whose key (the receipt above carries the check 0x4D7A2B): ours,
  // another, none (nonce 0), unknown (we hold none, or no check sent).
  {
    Psk k{};
    for (int i = 0; i < 16; i++) k[i] = uint8_t(i);
    const uint32_t n = 0x11223344, c = 0x4D7A2B;
    Psk other = k;
    other[0] ^= 1;
    CHECK(key_match(k, n, c) == KeyMatch::Ours);
    CHECK(key_match(other, n, c) == KeyMatch::Other);
    CHECK(key_match(k, 0, 0) == KeyMatch::None && key_match(std::nullopt, 0, 0) == KeyMatch::None);
    CHECK(key_match(std::nullopt, n, c) == KeyMatch::Unknown);
    CHECK(key_match(k, n, 0) == KeyMatch::Unknown);
    CHECK(std::strcmp(key_match_name(KeyMatch::Other), "other") == 0);
    // Never 0, which means "not sent": over many nonces, and different per nonce.
    bool zero = false, same = true;
    for (uint32_t n = 1; n < 20000; n++) zero |= key_check(k, n) == 0, same &= key_check(k, n) == key_check(k, 1);
    CHECK(!zero && !same);
  }

  // A control DATA frame from role 1 to role 0, epoch 0x01020304, counter 9,
  // payload "RC", tagged under the PSK 00..0f for the receiver's control
  // nonce 0x11223344 (D29). The tag was cross-checked with an independent
  // SipHash implementation.
  {
    Psk k;
    for (int i = 0; i < 16; i++) k[i] = uint8_t(i);
    LinkHeader h;
    h.type = kTypeData;
    h.epoch = 0x01020304;
    h.counter = 9;
    const uint8_t pay[] = {0x52, 0x43};
    auto f = build_mpdu(node_addr(id, 0), node_addr(id, 1), link_addr(id), h, pay, sizeof pay);
    const uint64_t tag = control_tag(k, 0x11223344, f.data(), f.size());
    append_control_tag(k, 0x11223344, &f);
    CHECK(verify_control_tag(k, 0x11223344, f.data(), f.size()));
    CHECK(!verify_control_tag(k, 0x11223345, f.data(), f.size()));
    CHECK(eq(f, {0x08, 0x00, 0x00, 0x00, 0x02, 0x57, 0x4E, 0x12, 0x34, 0x00, 0x02, 0x57, 0x4E, 0x12, 0x34, 0x01,
                 0x02, 0x57, 0x4E, 0x12, 0x34, 0xFF, 0x00, 0x00, 0x4E, 0x30, 0x00, 0x00, 0x04, 0x03, 0x02, 0x01,
                 0x09, 0x00, 0x00, 0x00, 0x52, 0x43, 0x5B, 0x82, 0xB1, 0x73, 0x57, 0xAB, 0xEF, 0xF3}));
    // Frame control, duration and sequence are outside the tag (the chip
    // sets Retry and may write the sequence); every other byte is inside.
    std::vector<uint8_t> g(f.begin(), f.end() - kTagLen);
    g[1] |= kFcRetry;
    g[22] = 0x55;
    CHECK(control_tag(k, 0x11223344, g.data(), g.size()) == tag);
    CHECK(control_tag(k, 0x11223345, g.data(), g.size()) != tag);  // another nonce
    for (size_t i : {size_t(4), size_t(10), size_t(16), size_t(25), size_t(28), size_t(32), size_t(36)}) {
      std::vector<uint8_t> x(f.begin(), f.end() - kTagLen);
      x[i] ^= 0x01;
      CHECK(control_tag(k, 0x11223344, x.data(), x.size()) != tag);
    }
  }

  // SipHash-2-4: the 64 reference vectors, key 00..0f, message 00..len-1
  // (github.com/veorq/SipHash vectors.h, CC0; copied from waybeam-p2p).
  {
    Psk k;
    for (int i = 0; i < 16; i++) k[i] = uint8_t(i);
    uint8_t m[64];
    for (int i = 0; i < 64; i++) m[i] = uint8_t(i);
  static const uint64_t kVec[64] = {
      0x726fdb47dd0e0e31ULL,
      0x74f839c593dc67fdULL,
      0x0d6c8009d9a94f5aULL,
      0x85676696d7fb7e2dULL,
      0xcf2794e0277187b7ULL,
      0x18765564cd99a68dULL,
      0xcbc9466e58fee3ceULL,
      0xab0200f58b01d137ULL,
      0x93f5f5799a932462ULL,
      0x9e0082df0ba9e4b0ULL,
      0x7a5dbbc594ddb9f3ULL,
      0xf4b32f46226bada7ULL,
      0x751e8fbc860ee5fbULL,
      0x14ea5627c0843d90ULL,
      0xf723ca908e7af2eeULL,
      0xa129ca6149be45e5ULL,
      0x3f2acc7f57c29bdbULL,
      0x699ae9f52cbe4794ULL,
      0x4bc1b3f0968dd39cULL,
      0xbb6dc91da77961bdULL,
      0xbed65cf21aa2ee98ULL,
      0xd0f2cbb02e3b67c7ULL,
      0x93536795e3a33e88ULL,
      0xa80c038ccd5ccec8ULL,
      0xb8ad50c6f649af94ULL,
      0xbce192de8a85b8eaULL,
      0x17d835b85bbb15f3ULL,
      0x2f2e6163076bcfadULL,
      0xde4daaaca71dc9a5ULL,
      0xa6a2506687956571ULL,
      0xad87a3535c49ef28ULL,
      0x32d892fad841c342ULL,
      0x7127512f72f27cceULL,
      0xa7f32346f95978e3ULL,
      0x12e0b01abb051238ULL,
      0x15e034d40fa197aeULL,
      0x314dffbe0815a3b4ULL,
      0x027990f029623981ULL,
      0xcadcd4e59ef40c4dULL,
      0x9abfd8766a33735cULL,
      0x0e3ea96b5304a7d0ULL,
      0xad0c42d6fc585992ULL,
      0x187306c89bc215a9ULL,
      0xd4a60abcf3792b95ULL,
      0xf935451de4f21df2ULL,
      0xa9538f0419755787ULL,
      0xdb9acddff56ca510ULL,
      0xd06c98cd5c0975ebULL,
      0xe612a3cb9ecba951ULL,
      0xc766e62cfcadaf96ULL,
      0xee64435a9752fe72ULL,
      0xa192d576b245165aULL,
      0x0a8787bf8ecb74b2ULL,
      0x81b3e73d20b49b6fULL,
      0x7fa8220ba3b2eceaULL,
      0x245731c13ca42499ULL,
      0xb78dbfaf3a8d83bdULL,
      0xea1ad565322a1a0bULL,
      0x60e61c23a3795013ULL,
      0x6606d7e446282b93ULL,
      0x6ca4ecb15c5f91e1ULL,
      0x9f626da15c9625f3ULL,
      0xe51b38608ef25f57ULL,
      0x958a324ceb064572ULL};

    int bad = 0;
    for (size_t len = 0; len < 64; len++) bad += siphash24(k, m, len) != kVec[len];
    CHECK(bad == 0);
    // The same digest however the input is split across update() calls
    // (control_tag hashes 4 + 18 + the rest): every two- and three-way split.
    int split_bad = 0;
    for (size_t len = 0; len < 64; len++)
      for (size_t a = 0; a <= len; a++)
        for (size_t b = a; b <= len; b++) {
          SipHash24 h(k);
          h.update(m, a);
          h.update(m + a, b - a);
          h.update(m + b, len - b);
          split_bad += h.final() != kVec[len];
        }
    CHECK(split_bad == 0);
  }

  // Statement v2: up, 8000 kbit/s, 3 ms queue, 12 expired, the auto mode (D46).
  {
    Statement s;
    s.link_up = true;
    s.capacity_kbps = 8000;
    s.queue_ms = 3;
    s.expired = 12;
    s.mode = NOW_MODE_AUTO;
    std::vector<uint8_t> b(kStatementLen);
    encode_statement(s, b.data());
    CHECK(eq(b, {0x57, 0x4E, 0x02, 0x01, 0x40, 0x1F, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x03}));
    auto d = decode_statement(b.data(), b.size());
    CHECK(d && d->link_up && d->capacity_kbps == 8000 && d->queue_ms == 3 && d->expired == 12 && d->mode == NOW_MODE_AUTO);
    // An older now_link's version 1, 16 bytes: read, with no mode.
    std::vector<uint8_t> v1(b.begin(), b.end() - 1);
    v1[2] = 1;
    d = decode_statement(v1.data(), v1.size());
    CHECK(d && d->capacity_kbps == 8000 && d->mode == NOW_MODE_UNKNOWN);
    CHECK(!decode_statement(b.data(), b.size() - 1));  // version 2 cut short
    v1[2] = 2;
    CHECK(!decode_statement(v1.data(), v1.size()));
    b[2] = 3;
    CHECK(!decode_statement(b.data(), b.size()));  // unknown version
  }

  // Link report (§12): -38 dBm, channel 44, retries + host drops.
  {
    const now_report r = {-38, 44, 0x0014};
    std::vector<uint8_t> b(NOW_REPORT_LEN);
    now_report_encode(&r, b.data());
    CHECK(eq(b, {0x57, 0x52, 0x01, 0xDA, 0x2C, 0x14, 0x00}));
    now_report d{};
    CHECK(now_report_decode(b.data(), b.size(), &d) && d.rssi_dbm == -38 && d.channel == 44 && d.reasons == 0x0014);
    CHECK(!now_report_decode(b.data(), b.size() - 1, &d));  // short
    b.push_back(0xEE);
    CHECK(now_report_decode(b.data(), b.size(), &d));  // a longer v1: tail ignored
    b[0] ^= 1;
    CHECK(!now_report_decode(b.data(), b.size(), &d));  // not a report
    b[0] ^= 1, b[2] = 2;
    CHECK(!now_report_decode(b.data(), b.size(), &d));  // unknown version
  }

  // Largest MPDU on the air: 24 + 12 + 3800 + 4; a control datagram leaves
  // room for its tag inside the same 3836 without the FCS (D27, D29).
  CHECK(kHdrsLen + kMaxPayload + kFcsLen == 3840);
  CHECK(kHdrsLen + kMaxControl + kTagLen == 3836);
  // The FCS: the CRC-32 check value, and an 802.11 frame's own FCS.
  {
    const uint8_t v[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(fcs32(v, sizeof v) == 0xCBF43926u);
    CHECK(fcs32(v, 0) == 0);
    std::vector<uint8_t> f(60, 0x5A);
    put_le32(f.data() + 56, fcs32(f.data(), 56));
    CHECK(fcs32(f.data(), 60) == 0x2144DF1Cu);  // the CRC-32 residue
    f[20] ^= 0x01;
    CHECK(fcs32(f.data(), 56) != get_le32(f.data() + 56));
  }
  // D31: scan_hit takes a camera's receipt on any link, and nothing else.
  {
    const uint16_t id = 0x1A2B;
    uint8_t b[kReceiptLen];
    Receipt r;
    r.heard_ago = 3;
    r.ctl_nonce = 0x99;
    LinkHeader rh;
    rh.type = kTypeReceipt;
    rh.epoch = 1;
    rh.counter = 7;
    LinkHeader dh = rh;
    dh.type = kTypeData;
    r.key_check = 0x123456;
    encode_receipt(r, b);
    auto cam = build_mpdu(group_addr(id), node_addr(id, 0), link_addr(id), rh, b, sizeof b);
    const auto h = scan_hit(cam.data(), cam.size());
    CHECK(h && h->link_id == id && h->heard_ago == 3 && h->nonce);
    CHECK(h && h->nonce == 0x99 && h->key_check == 0x123456);  // D34
    r.ctl_nonce = 0;
    encode_receipt(r, b);
    cam = build_mpdu(group_addr(id), node_addr(id, 0), link_addr(id), rh, b, sizeof b);
    CHECK(scan_hit(cam.data(), cam.size()) && !scan_hit(cam.data(), cam.size())->nonce);
    // A ground's receipt, another link's addr2, unicast addr1, DATA, short, version 2: none.
    const auto gnd = build_mpdu(group_addr(id), node_addr(id, 1), link_addr(id), rh, b, sizeof b);
    const auto mix = build_mpdu(group_addr(id), node_addr(0x5742, 0), link_addr(id), rh, b, sizeof b);
    const auto uni = build_mpdu(node_addr(id, 1), node_addr(id, 0), link_addr(id), rh, b, sizeof b);
    const auto dat = build_mpdu(group_addr(id), node_addr(id, 0), link_addr(id), dh, b, sizeof b);
    CHECK(!scan_hit(gnd.data(), gnd.size()) && !scan_hit(mix.data(), mix.size()) && !scan_hit(uni.data(), uni.size()));
    CHECK(!scan_hit(dat.data(), dat.size()) && !scan_hit(cam.data(), cam.size() - 1) && !scan_hit(cam.data(), 10));
    auto mg = cam;
    mg[0] = 0x00;  // a management frame's frame control
    CHECK(!scan_hit(mg.data(), mg.size()));
    auto v2 = cam;
    v2[kDot11Len + 1] = uint8_t(2 << 4 | kTypeReceipt);
    CHECK(!scan_hit(v2.data(), v2.size()));
    CHECK(is_link_addr(link_addr(id).data()) && !is_link_addr(group_addr(id).data()) && !is_link_addr(node_addr(id, 0).data()));
  }
  // D32: the JUMP payload.
  {
    uint8_t b[kJumpLen];
    encode_jump(JumpCmd{149, 0x1234}, b);
    CHECK(b[0] == kCmdJump && b[1] == 149 && b[2] == 0x34 && b[3] == 0x12);
    const auto j = decode_jump(b, sizeof b);
    CHECK(j && j->ch == 149 && j->ms_left == 0x1234);
    CHECK(!decode_jump(b, 3) && !decode_jump(b, 5));
    b[0] = 0x02;
    CHECK(!decode_jump(b, sizeof b));
  }
  // D39: the MODE payload, and the sender's mode in the link header's byte 3.
  {
    uint8_t b[kModeCmdLen + 1] = {};
    encode_mode_cmd(ModeCmd{5, 0x01F4}, b);
    CHECK(b[0] == kCmdMode && b[1] == 5 && b[2] == 0xF4 && b[3] == 0x01);
    const auto m = decode_mode_cmd(b, kModeCmdLen);
    CHECK(m && m->mode == 5 && m->ms_left == 500);
    CHECK(!decode_mode_cmd(b, 2) && !decode_mode_cmd(b, 5) && !decode_jump(b, kModeCmdLen));
    encode_jump(JumpCmd{36, 1}, b);
    CHECK(!decode_mode_cmd(b, kModeCmdLen));
    LinkHeader h;
    h.epoch = 7;
    h.mode = 1;
    const auto f = build_mpdu(group_addr(1), node_addr(1, 0), link_addr(1), h, b, 1);
    const auto v = view_mpdu(f.data(), f.size());
    CHECK(f[kDot11Len + 3] == 1 && v && v->hdr.mode == 1);
  }
  // D51: a SET and a SETTINGS are no JUMP or MODE, at any length: an older end ignores them.
  for (const uint8_t c : {kCmdSet, kCmdSettings})
    for (size_t n = 1; n <= kCmdMaxLen; n++) {
      std::vector<uint8_t> b(n, 1);
      b[0] = c;
      CHECK(!decode_jump(b.data(), n) && !decode_mode_cmd(b.data(), n));
    }
  return check_done("wire");
}
