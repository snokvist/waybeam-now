// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_rc's forwarding logic without a UART or sockets (src/rc/crsf_fwd.h).
#include <cerrno>
#include <cstring>
#include <vector>

#include "check.h"
#include "../src/rc/crsf_fwd.h"
#include "../src/rc/rc_osd.h"
#include "../src/osd/msp_dp.h"
#include <string>

using Bytes = std::vector<uint8_t>;

// A frame as the spec builds it: addr, len, type, payload, CRC over type + payload.
static Bytes frame_of(uint8_t addr, uint8_t type, const Bytes& pl) {
  Bytes f{addr, uint8_t(pl.size() + 2), type};
  f.insert(f.end(), pl.begin(), pl.end());
  f.push_back(crsf_crc8(f.data() + 2, pl.size() + 1));
  return f;
}
// ...with a counting fill pattern as the payload.
static Bytes frame(uint8_t addr, uint8_t type, size_t payload, uint8_t fill) {
  Bytes pl;
  for (size_t i = 0; i < payload; i++) pl.push_back(uint8_t(fill + i));
  return frame_of(addr, type, pl);
}
static Bytes rc(uint8_t fill) { return frame(CRSF_ADDR_FC, CRSF_TYPE_RC, 22, fill); }
static Bytes rc_ch(const uint16_t ch[16]) {
  Bytes pl(22);
  crsf_pack_channels(ch, pl.data());
  return frame_of(CRSF_ADDR_FC, CRSF_TYPE_RC, pl);
}
// LINK_STATISTICS as the ground sends it: downlink RSSI (int8 dBm) and LQ only.
static Bytes linkstats(int8_t dn_rssi, uint8_t dn_lq) {
  Bytes pl(10, 0);
  pl[7] = uint8_t(dn_rssi);
  pl[8] = dn_lq;
  return frame_of(CRSF_ADDR_FC, CRSF_TYPE_LINK_STATS, pl);
}
static Bytes cat(const Bytes& a, const Bytes& b) {
  Bytes d = a;
  d.insert(d.end(), b.begin(), b.end());
  return d;
}
// The grid a screen datagram draws, as wbn_osd's parser sees it: each row's
// text with trailing blanks cut, each cell's font page ('0'..'3': the
// colour), and the blink cells.
struct Grid {
  std::string row[20], page[20];
  int blink = 0;
  uint32_t draws = 0;
};
static Grid draw(const Bytes& out) {
  static msp_dp d;
  msp_dp_init(&d, 53, 20);
  msp_dp_feed(&d, out.data(), out.size());
  Grid g;
  g.draws = d.draws;
  for (int r = 0; r < 20; r++) {
    for (int c = 0; c < 53; c++) {
      g.row[r] += char(d.front[r][c].glyph);
      g.page[r] += char('0' + (d.front[r][c].attr & DP_ATTR_PAGE));
      if (d.front[r][c].attr & DP_ATTR_BLINK) g.blink++;
    }
    g.row[r].erase(g.row[r].find_last_not_of(' ') + 1);
  }
  return g;
}
// A row's two columns: the left from column 0, the right from column 26.
static std::string L(const std::string& r) {
  std::string s = r.substr(0, 26);
  s.erase(s.find_last_not_of(' ') + 1);
  return s;
}
static std::string R(const std::string& r) { return r.size() > 26 ? r.substr(r.find_first_not_of(' ', 26)) : ""; }
static Bytes tick(rc_osd* o, const rc_seen* s, uint64_t now) {
  uint8_t out[RC_OSD_MAX];
  const size_t n = rc_osd_tick(o, s, now, out);
  return Bytes(out, out + n);
}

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
    CHECK(udp_datagram(d.data(), d.size(), 7, 0, &l, &q, nullptr, &c) == 2);
    CHECK(c.rc == 2 && c.bad_addr == 1 && c.other == 1 && c.bad_len == 1 && c.bad == 0);
    CHECK(uart_tx_flush(&q, uart_wr, &u) == 0);
    CHECK(u.out == b);  // a replaced by b before any byte went out: the newest only
    CHECK(q.replaced == 1 && q.written == 1);

    Bytes broken = rc(6);
    broken.back() ^= 0xFF;
    Bytes d2 = broken;
    d2.insert(d2.end(), a.begin(), a.end());  // after a broken frame: not trusted
    udp_counts c2{};
    CHECK(udp_datagram(d2.data(), d2.size(), 7, 1, &l, &q, nullptr, &c2) == 0);
    CHECK(c2.bad == 1 && c2.rc == 0 && !uart_tx_pending(&q));

    // Only RC takes the lock: garbage and non-RC frames from B, even first,
    // leave it free for A; once A owns it, B's RC is refused whole.
    rc_lock l2{0, 0, 1000000};
    uart_tx q3{};
    udp_counts c3{};
    const Bytes junk{0x01, 0x02, 0x03};
    CHECK(udp_datagram(junk.data(), junk.size(), 9, 0, &l2, &q3, nullptr, &c3) == 0);
    CHECK(udp_datagram(ping.data(), ping.size(), 9, 10, &l2, &q3, nullptr, &c3) == 0);
    CHECK(l2.owner == 0 && !uart_tx_pending(&q3));
    CHECK(udp_datagram(a.data(), a.size(), 7, 20, &l2, &q3, nullptr, &c3) == 2 && l2.owner == 7);
    CHECK(udp_datagram(b.data(), b.size(), 9, 30, &l2, &q3, nullptr, &c3) == 0 && c3.locked_out == 1);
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
  // The 11-bit channel packing round-trips (the hub's layout).
  {
    uint16_t ch[16], back[16];
    for (int i = 0; i < 16; i++) ch[i] = uint16_t((172 + i * 109) & 0x7FF);
    ch[15] = 2047;
    uint8_t pl[22];
    crsf_pack_channels(ch, pl);
    crsf_unpack_channels(pl, back);
    CHECK(std::memcmp(ch, back, sizeof ch) == 0);
  }

  // LINK_STATISTICS: kept only from the RC owner while it is heard, never
  // queued for the UART, never a lock; a broken one ends the datagram.
  {
    rc_lock l{0, 0, 1000000};
    uart_tx q{};
    udp_counts c{};
    rc_seen s{};
    const Bytes d = cat(rc(1), linkstats(-45, 98));
    CHECK(udp_datagram(d.data(), d.size(), 7, 0, &l, &q, &s, &c) == 2);
    CHECK(c.rc == 1 && c.linkstats == 1 && s.ls_n == 1 && int8_t(s.ls[7]) == -45 && s.ls[8] == 98);
    CHECK(q.cur_len == 26 && q.next_len == 0);  // the RC frame only
    const Bytes alone = linkstats(-60, 50);
    CHECK(udp_datagram(alone.data(), alone.size(), 9, 10, &l, &q, &s, &c) == 0);  // not the owner
    CHECK(c.linkstats == 1 && c.other == 1 && s.ls_n == 1 && l.owner == 7);
    CHECK(udp_datagram(alone.data(), alone.size(), 7, 10, &l, &q, &s, &c) == 0);  // the owner, alone: kept
    CHECK(c.linkstats == 2 && s.ls[8] == 50);
    CHECK(udp_datagram(alone.data(), alone.size(), 7, 2000000, &l, &q, &s, &c) == 0);  // the owner went silent
    CHECK(c.linkstats == 2 && l.last_us == 0);  // and none of it took the lock
    Bytes broken = linkstats(-30, 99);
    broken[6] ^= 1;
    const Bytes d2 = cat(rc(2), broken);
    CHECK(udp_datagram(d2.data(), d2.size(), 7, 2000010, &l, &q, &s, &c) == 1);
    CHECK(c.bad == 1 && s.ls[8] == 50);
    // No UART (q NULL): RC is still taken, and seen.
    udp_counts c2{};
    const uint64_t n0 = s.rc_n;
    CHECK(udp_datagram(d.data(), d.size(), 7, 2000020, &l, nullptr, &s, &c2) == 1 && c2.rc == 1 && s.rc_n == n0 + 1);
  }

  // The OSD: every item in its place, "--" before anything is known; live
  // (DN, rate, sticks, channels 5-8); battery from the UART; RC LOST
  // blinking; nothing resent unchanged within a second.
  {
    rc_osd o{};
    rc_seen s{};
    rc_lock l{0, 0, 1000000};
    udp_counts c{};
    Grid g = draw(tick(&o, &s, 1000));
    CHECK(g.draws == 1 && L(g.row[0]) == " \x76\x01--" && L(g.row[1]) == " \x75\x01--" && g.row[2] == " RC --");
    CHECK(g.row[0].size() == 52 && R(g.row[0]) == "VID --" && g.page[0][46] == '0' && R(g.row[1]) == "CH --");
    CHECK(g.row[3].empty() && g.row[9].empty() && g.row[18].empty() && g.blink == 0);
    CHECK(tick(&o, &s, 200000).empty());  // the same screen, within the second
    CHECK(!tick(&o, &s, 1001000).empty());  // and again after it

    uint16_t ch[16];
    for (int i = 0; i < 16; i++) ch[i] = 992;
    ch[0] = 1811;  // A: 2011 us
    ch[2] = 172;   // T: 988 us
    ch[4] = 1811;  // 5: 2011 us
    const Bytes f = rc_ch(ch);
    uint64_t t = 1001000;  // the rate window opened at 1001000: 100 frames in exactly 1 s
    for (int i = 0; i < 100; i++, t += 10000) udp_datagram(f.data(), f.size(), 7, t, &l, nullptr, &s, &c);
    g = draw(tick(&o, &s, t));
    CHECK(L(g.row[0]) == " \x76\x01--");  // DN, no link stats yet
    CHECK(g.row[2] == " RC 100HZ");
    CHECK(g.row[18] == " A2011 E1500 T988 R1500");
    CHECK(g.row[19] == " 5:2011 6:1500 7:1500 8:1500");
    CHECK(g.blink == 0);

    const Bytes d = cat(f, linkstats(-45, 98));
    udp_datagram(d.data(), d.size(), 7, t, &l, nullptr, &s, &c);
    const Bytes bat = frame_of(CRSF_ADDR_FC, CRSF_TYPE_BATTERY, {0x00, 0x7E, 0, 12, 0, 1, 44, 80});  // 12.6 V
    rc_osd_telemetry(&o, bat.data(), bat.size(), t);
    g = draw(tick(&o, &s, t + 1));
    CHECK(L(g.row[0]) == " \x76\x01-45 \x7B" "98");
    CHECK(g.row[2].size() == 52 && R(g.row[2]) == "12.6\x06");
    CHECK(o.bat_n == 1 && o.bat_dv == 126);

    g = draw(tick(&o, &s, t + 300000));  // 300 ms without RC
    CHECK(g.row[9] == std::string(23, ' ') + "RC LOST" && g.blink == 7 && g.page[9].substr(23, 7) == "3333333");
    CHECK(g.row[18].empty() && L(g.row[2]) == " RC --" && L(g.row[0]).rfind(" \x76\x01-45", 0) == 0 && g.page[0][1] == '0');
    CHECK(tick(&o, &s, t + 500000).empty());  // unchanged
    g = draw(tick(&o, &s, t + 3000000));      // link stats and battery stale now
    CHECK(L(g.row[0]) == " \x76\x01--" && g.row[2] == " RC --" && g.row[9].find("RC LOST") != std::string::npos);

    // A battery frame too short, or another type, is ignored.
    const Bytes other = frame(CRSF_ADDR_FC, 0x21, 4, 1);
    rc_osd_telemetry(&o, other.data(), other.size(), t);
    CHECK(o.bat_n == 1);

    // --no-sticks: RC back, its rate shown, the stick rows left off.
    o.no_sticks = 1;
    udp_datagram(f.data(), f.size(), 7, t + 3000000, &l, nullptr, &s, &c);
    g = draw(tick(&o, &s, t + 3000001));
    CHECK(g.row[2].rfind(" RC ", 0) == 0 && g.row[2] != " RC --" && g.row[18].empty() && g.row[19].empty());
  }

  // The camera's own facts, no RC needed: now_link's report (UP, the link
  // line, CH) and venc's sidecar (VID).
  {
    rc_osd o{};
    rc_seen s{};
    auto report = [&](int8_t rssi, uint16_t reasons, uint64_t at) {
      const now_report r = {rssi, 44, reasons};
      uint8_t b[NOW_REPORT_LEN];
      now_report_encode(&r, b);
      rc_osd_local(&o, b, sizeof b, at);
    };
    report(-38, 0x14, 1000);  // retries + host drops
    Grid g = draw(tick(&o, &s, 1000));
    CHECK(L(g.row[1]) == " \x75\x01-38" && L(g.row[0]) == " \x76\x01--");
    CHECK(g.row[3] == " LINK RETRIES" && g.page[3].substr(1, 12) == std::string(12, '2'));  // amber
    CHECK(g.row[1].size() == 52 && R(g.row[1]) == "CH 44");
    report(0, 0x01, 2000);  // down, nothing heard
    g = draw(tick(&o, &s, 2000));
    CHECK(L(g.row[1]) == " \x75\x01--" && g.row[3] == " LINK DOWN" && g.page[3][1] == '3');
    report(-40, 0x81, 3000);  // down during a scan: the scan, amber
    g = draw(tick(&o, &s, 3000));
    CHECK(g.row[3] == " LINK SCAN" && g.page[3][1] == '2');
    report(-40, 0x8000, 4000);  // only a bit this build does not know: no link line
    g = draw(tick(&o, &s, 4000));
    CHECK(g.row[3].empty() && R(g.row[1]) == "CH 44");
    g = draw(tick(&o, &s, 2100000));  // stale: UP and CH read "--", the link line goes
    CHECK(L(g.row[1]) == " \x75\x01--" && R(g.row[1]) == "CH --" && g.row[3].empty());
    CHECK(R(g.row[0]) == "VID --" && g.page[0][46] == '0');  // no frame yet: not red

    // Sidecar frames (big-endian): 100 in a second, 10000 bytes each.
    auto sidecar = [](uint8_t version, uint8_t type, uint8_t stream, uint8_t flags, size_t n) {
      Bytes b(n, 0);
      b[0] = 0x52, b[1] = 0x54, b[2] = 0x50, b[3] = 0x53, b[4] = version, b[5] = type, b[6] = stream, b[7] = flags;
      if (n >= 56) b[54] = 0x27, b[55] = 0x10;  // frame_size_bytes 10000
      return b;
    };
    const Bytes good = sidecar(1, 2, 0, 0x02, 64);
    const Bytes bad[] = {sidecar(2, 2, 0, 0x02, 64), sidecar(1, 3, 0, 0x02, 64), sidecar(1, 2, 1, 0x02, 64), sidecar(1, 2, 0, 0x02, 51)};
    for (const Bytes& b : bad) rc_osd_local(&o, b.data(), b.size(), 2200000);
    CHECK(o.local_bad == 4 && o.vid_n == 0);
    uint64_t t = 2200000;  // the window opened at 2100000
    for (int i = 0; i < 100; i++, t += 9000) rc_osd_local(&o, good.data(), good.size(), t);
    const Bytes no_size = sidecar(1, 2, 0, 0x01, 52);  // a key frame without ENC_INFO: counted, no bytes
    rc_osd_local(&o, no_size.data(), no_size.size(), t);
    g = draw(tick(&o, &s, 3100000));
    CHECK(o.vid_n == 101 && R(g.row[0]) == "VID 101FPS 8.0MBPS" && g.row[0].size() == 52 && g.page[0][34] == '0');
    for (int i = 0; i < 100; i++, t += 9000) rc_osd_local(&o, good.data(), good.size(), t);
    g = draw(tick(&o, &s, 5100000));  // 100 frames in a 2 s window
    CHECK(R(g.row[0]) == "VID 50FPS 4.0MBPS");
    for (int i = 0; i < 100; i++, t += 9000) rc_osd_local(&o, good.data(), good.size(), t);
    g = draw(tick(&o, &s, 6100300));  // a tick 300 us late: 100, not 99
    CHECK(R(g.row[0]) == "VID 100FPS 8.0MBPS");
    g = draw(tick(&o, &s, t + 2000000));  // 2 s without a frame: red
    CHECK(R(g.row[0]) == "VID --" && g.page[0][46] == '3');
  }
  return check_done("rc");
}
