// SPDX-License-Identifier: GPL-2.0-or-later
// The IP tunnel's glue (ARCHITECTURE D32): which control path a packet read
// from the TUN interface takes, and the rate caps. Pure, so it is tested
// headless (tests/tunnel_test.cpp); the interface itself is open_tun().
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace now {

constexpr uint16_t kTelemetryPort = 14550;  // the hub's CRSF/telemetry port (port registry)
constexpr size_t kTunMtu = 1400;            // D32: one retry chain at MCS2 stays inside video's 20 ms
constexpr size_t kRcMaxPacket = 128;        // D32: the largest IP packet the RC slot takes

enum class TunPath : uint8_t { Bulk, Telemetry, Rc, Multicast };

// An IPv4 packet (IPv6 is off on the interface). Telemetry: UDP from or to
// port 14550. Rc: on the ground only, UDP to port 14550 whose payload starts
// with a CRSF RC-channels frame (address byte 0xC8, 0xEE or 0xEA, type 0x16),
// at most 128 bytes. A fragment past the first carries no UDP header: bulk.
// Multicast (224.0.0.0/4) and broadcast (255.255.255.255, the /30's
// 10.5.0.3): dropped, since the link has one peer; desktop discovery daemons
// (SSDP, WS-Discovery, mDNS, IGMP, NetBIOS) send them out of every interface.
inline TunPath classify(const uint8_t* p, size_t n, bool ground) {
  if (n < 20 || (p[0] >> 4) != 4) return TunPath::Bulk;
  const bool bcast = (p[16] == 255 && p[17] == 255 && p[18] == 255 && p[19] == 255) ||
                     (p[16] == 10 && p[17] == 5 && p[18] == 0 && p[19] == 3);
  if ((p[16] & 0xF0) == 0xE0 || bcast) return TunPath::Multicast;
  const size_t ihl = size_t(p[0] & 0x0F) * 4;
  const bool later_fragment = ((p[6] & 0x1F) | p[7]) != 0;
  if (p[9] != 17 || ihl < 20 || n < ihl + 8 || later_fragment) return TunPath::Bulk;
  const uint16_t src = uint16_t(p[ihl] << 8 | p[ihl + 1]), dst = uint16_t(p[ihl + 2] << 8 | p[ihl + 3]);
  if (src != kTelemetryPort && dst != kTelemetryPort) return TunPath::Bulk;
  const uint8_t* u = p + ihl + 8;
  const bool crsf_rc = n >= ihl + 8 + 3 && (u[0] == 0xC8 || u[0] == 0xEE || u[0] == 0xEA) && u[2] == 0x16;
  return ground && dst == kTelemetryPort && crsf_rc && n <= kRcMaxPacket ? TunPath::Rc : TunPath::Telemetry;
}

// A token bucket in bytes: `rate_bps` bit/s, `burst` bytes deep, full at start.
class TokenBucket {
 public:
  TokenBucket(uint32_t rate_bps, uint32_t burst) : rate_(rate_bps), burst_(burst), tokens_(double(burst)) {}
  // Takes `bytes` if the bucket holds them; false: over the cap, drop.
  bool take(size_t bytes, uint64_t now_us) {
    if (!have_t_ || now_us > t_us_) {  // time only moves forward: a late stamp credits nothing twice
      if (have_t_) tokens_ += double(now_us - t_us_) * rate_ / 8e6;
      if (tokens_ > burst_) tokens_ = burst_;
      t_us_ = now_us;
      have_t_ = true;
    }
    if (tokens_ < double(bytes)) return false;
    tokens_ -= double(bytes);
    return true;
  }

 private:
  double rate_, burst_, tokens_;
  uint64_t t_us_ = 0;
  bool have_t_ = false;
};

// D32: the caps. Bulk 500 kbit/s; port 14550 its own 200 kbit/s; 4 KiB each.
constexpr uint32_t kTunCapBps = 500000, kTelemetryCapBps = 200000, kTunBurst = 4096;

// Creates and configures the TUN interface `wbn0`: camera (role 0) 10.5.0.1,
// ground (role 1) 10.5.0.2, /30, MTU 1400, IPv6 and multicast off, up. A non-blocking fd,
// or -1 and *err. Needs root (CAP_NET_ADMIN).
int open_tun(uint8_t role, std::string* err);

}  // namespace now
