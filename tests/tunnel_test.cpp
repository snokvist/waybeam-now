// SPDX-License-Identifier: GPL-2.0-or-later
// The tunnel's glue (D32): which path a packet from wbn0 takes, and the caps.
#include <cstring>
#include <vector>

#include "check.h"
#include "../src/tunnel.h"

using namespace now;

// An IPv4 packet: protocol, ports (UDP/TCP), payload.
static std::vector<uint8_t> ip(uint8_t proto, uint16_t sport, uint16_t dport, std::vector<uint8_t> pay,
                               uint16_t frag = 0) {
  std::vector<uint8_t> p(20 + 8);
  p[0] = 0x45;
  p[6] = uint8_t(frag >> 8);
  p[7] = uint8_t(frag);
  p[9] = proto;
  p[20] = uint8_t(sport >> 8);
  p[21] = uint8_t(sport);
  p[22] = uint8_t(dport >> 8);
  p[23] = uint8_t(dport);
  p.insert(p.end(), pay.begin(), pay.end());
  return p;
}
static TunPath cls(const std::vector<uint8_t>& p, bool ground = true) { return classify(p.data(), p.size(), ground); }

int main() {
  std::vector<uint8_t> rc = {0xC8, 0x18, 0x16};
  rc.resize(26);  // a CRSF RC-channels frame: 26 bytes
  // The ground's RC to the camera's port 14550: the RC slot.
  CHECK(cls(ip(17, 40000, 14550, rc)) == TunPath::Rc);
  // ...but not on the camera, nor from the port, nor over 128 bytes, nor
  // another CRSF type or sync byte: those are telemetry.
  CHECK(cls(ip(17, 40000, 14550, rc), false) == TunPath::Telemetry);
  CHECK(cls(ip(17, 14550, 40000, rc)) == TunPath::Telemetry);
  std::vector<uint8_t> big = rc;
  big.resize(128 - 28 + 1);
  CHECK(cls(ip(17, 40000, 14550, big)) == TunPath::Telemetry);
  big.resize(128 - 28);
  CHECK(cls(ip(17, 40000, 14550, big)) == TunPath::Rc);
  std::vector<uint8_t> lstats = {0xC8, 0x0C, 0x14};
  CHECK(cls(ip(17, 40000, 14550, lstats)) == TunPath::Telemetry);
  for (uint8_t a : {uint8_t(0xEE), uint8_t(0xEA)}) {  // the other CRSF address bytes
    std::vector<uint8_t> f = {a, 0x18, 0x16};
    CHECK(cls(ip(17, 40000, 14550, f)) == TunPath::Rc);
  }
  std::vector<uint8_t> other_sync = {0xEC, 0x18, 0x16};
  CHECK(cls(ip(17, 40000, 14550, other_sync)) == TunPath::Telemetry);
  CHECK(cls(ip(17, 40000, 14550, {})) == TunPath::Telemetry);  // empty UDP to 14550
  // Everything else is bulk: other ports, TCP, a later fragment, IPv6, runts.
  CHECK(cls(ip(17, 40000, 5600, rc)) == TunPath::Bulk);
  CHECK(cls(ip(6, 40000, 14550, rc)) == TunPath::Bulk);
  CHECK(cls(ip(17, 40000, 14550, rc, 0x0010)) == TunPath::Bulk);   // offset 16: no UDP header
  CHECK(cls(ip(17, 40000, 14550, rc, 0x2000)) == TunPath::Rc);     // first fragment (MF): has it
  auto v6 = ip(17, 40000, 14550, rc);
  v6[0] = 0x60;
  CHECK(cls(v6) == TunPath::Bulk);
  auto runt = ip(17, 40000, 14550, rc);
  CHECK(classify(runt.data(), 27, true) == TunPath::Bulk && classify(runt.data(), 19, true) == TunPath::Bulk);
  // Multicast to any port is dropped: SSDP, mDNS, IGMP.
  auto mc = ip(17, 32854, 1900, {1, 2, 3});
  mc[16] = 239;
  CHECK(cls(mc) == TunPath::Multicast);
  mc[16] = 224;
  mc[9] = 2;  // IGMP
  CHECK(cls(mc) == TunPath::Multicast);
  auto bc = ip(17, 137, 137, {1});  // NetBIOS to the limited and the /30 broadcast
  bc[16] = bc[17] = bc[18] = bc[19] = 255;
  CHECK(cls(bc) == TunPath::Multicast);
  bc[16] = 10, bc[17] = 5, bc[18] = 0, bc[19] = 3;
  CHECK(cls(bc) == TunPath::Multicast);
  bc[19] = 1;  // the camera itself
  CHECK(cls(bc) == TunPath::Bulk);
  auto opts = ip(17, 40000, 14550, rc);  // IHL 6: the ports move by 4 bytes
  opts[0] = 0x46;
  opts.insert(opts.begin() + 20, 4, 0);
  CHECK(cls(opts) == TunPath::Rc);

  // The bucket: 4096 bytes at once, then the rate (500 kbit/s = 62.5 B/ms).
  {
    TokenBucket b(kTunCapBps, kTunBurst);
    int ok = 0;
    for (int i = 0; i < 10; i++) ok += b.take(1000, 0);
    CHECK(ok == 4);
    CHECK(!b.take(1000, 10000));  // 10 ms: 625 + 96 bytes
    CHECK(b.take(1000, 20000));   // 20 ms: about 1346
    // Over 10 s at 1000-byte packets every 1 ms (8 Mbit/s offered): about 500 kbit/s passes.
    TokenBucket c(kTunCapBps, kTunBurst);
    uint64_t pass = 0;
    for (uint64_t t = 0; t < 10000; t++) pass += c.take(1000, t * 1000) ? 1000 : 0;
    CHECK(pass >= 625000 && pass <= 625000 + kTunBurst + 1000);
    // A clock that goes back (two threads) adds nothing.
    TokenBucket d(kTelemetryCapBps, 100);
    CHECK(d.take(100, 5000) && !d.take(100, 4000) && !d.take(1, 5000));
  }
  // The shaper (queue, then drop): 1000-byte packets offered at 8 Mbit/s
  // for 10 s pass at the cap, in order; the rest is dropped only when 16
  // wait. Offered just under the cap, nothing is dropped.
  {
    Shaper s(kTunCapBps, kTunBurst);
    uint64_t pass = 0, drop = 0;
    uint32_t seq = 0, last = 0;
    bool order = true;
    for (uint64_t t = 0; t < 10000; t++) {
      std::vector<uint8_t> pk(1000);
      std::memcpy(pk.data(), &++seq, 4);
      drop += !s.push(std::move(pk));
      s.release(t * 1000, [&](std::vector<uint8_t> q) {
        uint32_t v;
        std::memcpy(&v, q.data(), 4);
        order &= v > last;
        last = v;
        pass += q.size();
      });
      CHECK(s.held() <= kTunHeld);
    }
    CHECK(order && pass >= 625000 && pass <= 625000 + kTunBurst + 1000 && drop > 9000);
    Shaper u(kTunCapBps, kTunBurst);
    uint64_t udrop = 0, upass = 0;
    for (uint64_t t = 0; t < 10000; t += 20) {  // 1000 B every 20 ms = 400 kbit/s
      udrop += !u.push(std::vector<uint8_t>(1000));
      u.release(t * 1000, [&](std::vector<uint8_t> q) { upass += q.size(); });
    }
    CHECK(udrop == 0 && upass >= 499000);
    // due_us: when the next held packet fits.
    Shaper w(8000, 100);  // 1 byte per ms
    CHECK(w.due_us() == 0 && w.push(std::vector<uint8_t>(100)) && w.push(std::vector<uint8_t>(50)));
    int got = 0;
    w.release(1000, [&](std::vector<uint8_t>) { got++; });
    CHECK(got == 1 && w.held() == 1 && w.due_us() >= 1000 + 50000 && w.due_us() <= 1000 + 50002);
  }
  {  // D38, --tun-udp: the app's payload as wbn0 would carry it, and back.
    std::vector<uint8_t> p(kUdpWrap);
    p.insert(p.end(), rc.begin(), rc.end());  // 26 bytes, even
    udp_wrap(p.data(), rc.size());
    const std::vector<uint8_t> want = {0x45, 0, 0, 54, 0, 0, 0x40, 0, 64, 17, 0, 0, 10, 5, 0, 2, 10, 5, 0, 1,
                                       0x38, 0xD6, 0x38, 0xD6, 0, 34, 0, 0};
    auto hdr_ok = [](const std::vector<uint8_t>& q) {  // the header checksum folds to 0xFFFF
      uint32_t s = 0;
      for (size_t i = 0; i < 20; i += 2) s += uint32_t(q[i] << 8 | q[i + 1]);
      while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
      return s == 0xFFFF;
    };
    std::vector<uint8_t> h(p.begin(), p.begin() + kUdpWrap);
    h[10] = h[11] = 0;
    CHECK(h == want && hdr_ok(p));
    CHECK(cls(p) == TunPath::Rc);                // the ground's RC takes the RC slot,
    CHECK(cls(p, false) == TunPath::Telemetry);  // as from wbn0
    std::vector<uint8_t> odd(kUdpWrap + 7, 1);
    udp_wrap(odd.data(), 7);
    CHECK(hdr_ok(odd) && cls(odd) == TunPath::Telemetry);
    std::vector<uint8_t> none(kUdpWrap);  // an empty payload is a 28-byte packet
    udp_wrap(none.data(), 0);
    CHECK(hdr_ok(none) && none[3] == 28 && none[25] == 8);

    // The camera's packet for the app: 10.5.0.1:14550 -> 10.5.0.2:P.
    auto back = [](std::vector<uint8_t> q) {
      std::swap_ranges(q.begin() + 12, q.begin() + 16, q.begin() + 16);  // source and destination swap
      q[22] = 0x9C;  // destination port 40000; the source stays 14550
      q[23] = 0x40;
      return q;
    };
    const uint8_t* pl = nullptr;
    size_t pn = 0;
    std::vector<uint8_t> b = back(p);
    CHECK(udp_unwrap(b.data(), b.size(), &pl, &pn) && pn == rc.size() && std::memcmp(pl, rc.data(), pn) == 0);
    auto refused = [&](std::vector<uint8_t> q) { return !udp_unwrap(q.data(), q.size(), &pl, &pn); };
    CHECK(refused(p));  // to the camera, not to this end
    std::vector<uint8_t> q = b;
    q[9] = 6;
    CHECK(refused(q));  // TCP
    q = b;
    q[7] = 1;
    CHECK(refused(q));  // a later fragment
    q = b;
    q[6] |= 0x20;
    CHECK(refused(q));  // more fragments follow
    q = b;
    q[20] = q[21] = 0x01;
    q[22] = q[23] = 0x01;
    CHECK(refused(q));  // neither port 14550
    q = b;
    q[0] = 0x46;
    CHECK(refused(q));  // IP options
    q = b;
    q[3] = uint8_t(q.size() + 1);
    CHECK(refused(q));  // longer than what arrived
    q = b;
    q[25] = 9;
    CHECK(refused(q));  // UDP length disagrees
    CHECK(refused(std::vector<uint8_t>(b.begin(), b.begin() + 27)));  // a runt
  }
  return check_done("tunnel");
}
