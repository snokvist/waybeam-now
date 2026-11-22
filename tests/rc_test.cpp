// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_rc's forwarding logic without a UART or sockets (src/rc/crsf_fwd.h).
#include <cerrno>
#include <cstring>
#include <vector>

#include "check.h"
#include "../src/rc/crsf_fwd.h"

using Bytes = std::vector<uint8_t>;

// A frame as the spec builds it: addr, len, type, payload, CRC over type + payload.
static Bytes frame(uint8_t addr, uint8_t type, size_t payload, uint8_t fill) {
  Bytes f{addr, uint8_t(payload + 2), type};
  for (size_t i = 0; i < payload; i++) f.push_back(uint8_t(fill + i));
  f.push_back(crsf_crc8(f.data() + 2, payload + 1));
  return f;
}
static Bytes rc(uint8_t fill) { return frame(CRSF_ADDR_FC, CRSF_TYPE_RC, 22, fill); }

// A UART stand-in: accepts up to `room` bytes per call; 0 is EAGAIN, kEio EIO.
static const size_t kEio = size_t(-1);
struct Uart {
  Bytes out;
  std::vector<size_t> room;  // per call; empty: take everything
  size_t call = 0;
};
static ssize_t uart_wr(void* ctx, const uint8_t* p, size_t n) {
  Uart* u = static_cast<Uart*>(ctx);
  size_t r = u->call < u->room.size() ? u->room[u->call] : n;
  u->call++;
  if (r == kEio) {
    errno = EIO;
    return -1;
  }
  if (r == 0) {
    errno = EAGAIN;
    return -1;
  }
  if (r > n) r = n;
  u->out.insert(u->out.end(), p, p + r);
  return ssize_t(r);
}

static void collect(void* ctx, const uint8_t* f, size_t n) {
  static_cast<std::vector<Bytes>*>(ctx)->push_back(Bytes(f, f + n));
}

int main() {
  // The CRC: the CRSF check value for "123456789" with poly 0xD5 is 0xBC.
  {
    const char* s = "123456789";
    CHECK(crsf_crc8(reinterpret_cast<const uint8_t*>(s), 9) == 0xBC);
  }

  // Frame checks: whole, incomplete, broken.
  {
    Bytes f = rc(1);
    CHECK(f.size() == 26 && f[1] == CRSF_RC_LEN);
    CHECK(crsf_frame(f.data(), f.size()) == 26);
    CHECK(crsf_frame(f.data(), 25) == 0);
    CHECK(crsf_frame(f.data(), 1) == 0);
    f[10] ^= 1;
    CHECK(crsf_frame(f.data(), f.size()) == -1);  // bad CRC
    Bytes bad_len{0xC8, 1, 0x16};
    CHECK(crsf_frame(bad_len.data(), bad_len.size()) == -1);
    Bytes big{0xC8, 63};
    CHECK(crsf_frame(big.data(), big.size()) == -1);
  }

  // A datagram: RC for the FC forwarded verbatim; other addresses, types and
  // lengths counted and skipped; a broken frame ends the datagram.
  {
    uart_tx q{};
    udp_counts c{};
    Uart u;
    Bytes d;
    const Bytes a = rc(1), ee = frame(0xEE, CRSF_TYPE_RC, 22, 2), ping = frame(CRSF_ADDR_FC, 0x28, 2, 3),
                short_rc = frame(CRSF_ADDR_FC, CRSF_TYPE_RC, 10, 4), b = rc(5);
    for (const Bytes* f : {&a, &ee, &ping, &short_rc, &b}) d.insert(d.end(), f->begin(), f->end());
    rc_lock l{0, 0, 1000000};
    CHECK(udp_datagram(d.data(), d.size(), 7, 0, &l, &q, &c) == 2);
    CHECK(c.rc == 2 && c.bad_addr == 1 && c.other == 1 && c.bad_len == 1 && c.bad == 0);
    CHECK(uart_tx_flush(&q, uart_wr, &u) == 0);
    CHECK(u.out == b);  // a replaced by b before any byte went out: the newest only
    CHECK(q.replaced == 1 && q.written == 1);

    Bytes broken = rc(6);
    broken.back() ^= 0xFF;
    Bytes d2 = broken;
    d2.insert(d2.end(), a.begin(), a.end());  // after a broken frame: not trusted
    udp_counts c2{};
    CHECK(udp_datagram(d2.data(), d2.size(), 7, 1, &l, &q, &c2) == 0);
    CHECK(c2.bad == 1 && c2.rc == 0 && !uart_tx_pending(&q));

    // Only RC takes the lock: garbage and non-RC frames from B, even first,
    // leave it free for A; once A owns it, B's RC is refused whole.
    rc_lock l2{0, 0, 1000000};
    uart_tx q3{};
    udp_counts c3{};
    const Bytes junk{0x01, 0x02, 0x03};
    CHECK(udp_datagram(junk.data(), junk.size(), 9, 0, &l2, &q3, &c3) == 0);
    CHECK(udp_datagram(ping.data(), ping.size(), 9, 10, &l2, &q3, &c3) == 0);
    CHECK(l2.owner == 0 && !uart_tx_pending(&q3));
    CHECK(udp_datagram(a.data(), a.size(), 7, 20, &l2, &q3, &c3) == 2 && l2.owner == 7);
    CHECK(udp_datagram(b.data(), b.size(), 9, 30, &l2, &q3, &c3) == 0 && c3.locked_out == 1);
    Uart u3;
    CHECK(uart_tx_flush(&q3, uart_wr, &u3) == 0 && u3.out == a);
  }

  // The UART write: a frame that has started is finished first, its tail
  // before anything newer; a newer frame replaces only an unstarted one.
  {
    uart_tx q{};
    Uart u;
    u.room = {10, 0};  // 10 bytes, then would block
    const Bytes a = rc(1), b = rc(2), c = rc(3);
    uart_tx_offer(&q, a.data(), a.size());
    CHECK(uart_tx_flush(&q, uart_wr, &u) == 1 && q.shorts == 1 && q.cur_off == 10);
    uart_tx_offer(&q, b.data(), b.size());  // a has started: b waits
    uart_tx_offer(&q, c.data(), c.size());  // c replaces the waiting b
    CHECK(q.replaced == 1);
    u.room.clear();
    CHECK(uart_tx_flush(&q, uart_wr, &u) == 0);
    Bytes want = a;
    want.insert(want.end(), c.begin(), c.end());
    CHECK(u.out == want && q.written == 2);

    uart_tx q2{};
    Uart u2;
    u2.room = {0};  // blocked before the first byte
    uart_tx_offer(&q2, a.data(), a.size());
    CHECK(uart_tx_flush(&q2, uart_wr, &u2) == 1 && q2.cur_off == 0);
    uart_tx_offer(&q2, b.data(), b.size());  // nothing written yet: b replaces a
    u2.room.clear();
    CHECK(uart_tx_flush(&q2, uart_wr, &u2) == 0 && u2.out == b && q2.replaced == 1);

    // A write error mid-frame is fatal: nothing more is written after the
    // cut frame, so the FC never sees half of one glued to the next.
    uart_tx q4{};
    Uart u4;
    u4.room = {10, kEio};
    uart_tx_offer(&q4, a.data(), a.size());
    CHECK(uart_tx_flush(&q4, uart_wr, &u4) == 1);
    uart_tx_offer(&q4, b.data(), b.size());
    CHECK(uart_tx_flush(&q4, uart_wr, &u4) == -1 && q4.errors == 1 && u4.out.size() == 10);
  }

  // The lock: the first sender owns it; another is refused until the owner
  // has been silent for the timeout, then takes over (the telemetry target
  // follows); telemetry stops while the owner is silent.
  {
    rc_lock l{0, 0, 1000000};
    const uint32_t g1 = 0x0200050a, g2 = 0x0300050a;
    CHECK(!rc_lock_active(&l, 0));
    CHECK(rc_lock_accept(&l, g1, 100) == 2);
    CHECK(rc_lock_accept(&l, g1, 200000) == 1);
    CHECK(rc_lock_accept(&l, g2, 300000) == 0);
    CHECK(rc_lock_active(&l, 1199999) == g1);
    CHECK(rc_lock_active(&l, 1200000) == 0);  // silent 1 s: no telemetry
    CHECK(rc_lock_accept(&l, g2, 1200000) == 2 && rc_lock_active(&l, 1200001) == g2);
  }

  // The UART stream: frames split across reads, noise skipped, resync after
  // a broken frame.
  {
    uart_rx r{};
    std::vector<Bytes> got;
    const Bytes bat = frame(CRSF_ADDR_FC, 0x08, 8, 7), lq = frame(0xEA, 0x14, 10, 9);
    Bytes s{0x00, 0xFF};  // noise before
    s.insert(s.end(), bat.begin(), bat.end());
    Bytes broken = lq;
    broken[5] ^= 0x55;
    s.insert(s.end(), broken.begin(), broken.end());
    s.insert(s.end(), lq.begin(), lq.end());
    for (size_t i = 0; i < s.size(); i += 7) uart_rx_feed(&r, s.data() + i, std::min<size_t>(7, s.size() - i), collect, &got);
    CHECK(got.size() == 2);
    if (got.size() == 2) CHECK(got[0] == bat && got[1] == lq);
    CHECK(r.frames == 2 && r.skipped > 0 && r.len == 0);

    // More than the buffer at once: nothing lost or overrun.
    uart_rx r2{};
    std::vector<Bytes> got2;
    Bytes many;
    for (int i = 0; i < 40; i++) many.insert(many.end(), bat.begin(), bat.end());
    uart_rx_feed(&r2, many.data(), many.size(), collect, &got2);
    CHECK(got2.size() == 40 && r2.skipped == 0);
  }
  return check_done("rc");
}
