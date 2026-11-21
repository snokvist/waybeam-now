// SPDX-License-Identifier: GPL-2.0-or-later
// docs/WIRE.md §10: the three byte examples, encoded and decoded exactly.
#include <cstring>
#include <vector>

#include "check.h"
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
                 0x02, 0x57, 0x4E, 0x12, 0x34, 0xFF, 0x00, 0x00, 0x4E, 0x20, 0x01, 0x00, 0xD4, 0xC3, 0xB2, 0xA1,
                 0x07, 0x00, 0x00, 0x00}));
    std::vector<uint8_t> m = f;
    m.push_back(0xAB);
    auto v = view_mpdu(m.data(), m.size());
    CHECK(v.has_value());
    CHECK(v->hdr.magic == kMagic && v->hdr.version == 2 && v->hdr.type == kTypeData);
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
    r.trials = 0;
    r.heard_ago = 0;
    uint8_t body[kReceiptLen];
    encode_receipt(r, body);
    auto f = build_mpdu(group_addr(id), node_addr(id, 1), link_addr(id), h, body, sizeof body);
    CHECK(eq(f, {0x08, 0x00, 0x00, 0x00, 0x03, 0x57, 0x4E, 0x12, 0x34, 0xFF, 0x02, 0x57, 0x4E, 0x12, 0x34, 0x01,
                 0x02, 0x57, 0x4E, 0x12, 0x34, 0xFF, 0x00, 0x00, 0x4E, 0x21, 0x00, 0x00, 0x04, 0x03, 0x02, 0x01,
                 0x03, 0x00, 0x00, 0x00, 0xD4, 0xC3, 0xB2, 0xA1, 0x07, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00,
                 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}));
    CHECK(f.size() + kFcsLen == 64);  // "On the air it is 64 bytes with the FCS"
    auto d = decode_receipt(f.data() + kHdrsLen, kReceiptLen);
    CHECK(d && d->peer_epoch == 0xA1B2C3D4 && d->highest == 7 && d->unique == 6 && d->retried == 1);
    CHECK(d && d->trials == 0 && d->heard_ago == 0);
    CHECK(!decode_receipt(f.data() + kHdrsLen, kReceiptLen - 1));
  }

  // Statement: up, 8000 kbit/s, 3 ms queue, 12 expired.
  {
    Statement s;
    s.link_up = true;
    s.capacity_kbps = 8000;
    s.queue_ms = 3;
    s.expired = 12;
    std::vector<uint8_t> b(kStatementLen);
    encode_statement(s, b.data());
    CHECK(eq(b, {0x57, 0x4E, 0x01, 0x01, 0x40, 0x1F, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00}));
    auto d = decode_statement(b.data(), b.size());
    CHECK(d && d->link_up && d->capacity_kbps == 8000 && d->queue_ms == 3 && d->expired == 12);
    b[2] = 2;
    CHECK(!decode_statement(b.data(), b.size()));  // unknown version
  }

  // Largest MPDU on the air: 24 + 12 + 3800 + 4 (v2).
  CHECK(kHdrsLen + kMaxPayload + kFcsLen == 3840);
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
  return check_done("wire");
}
