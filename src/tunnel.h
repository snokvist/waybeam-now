// SPDX-License-Identifier: GPL-2.0-or-later
// The IP tunnel's glue (ARCHITECTURE D32): which control path a packet read
// from the TUN interface takes, and the rate caps. Pure, so it is tested
// headless (tests/tunnel_test.cpp); the interface itself is open_tun().
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "now/wire.h"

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
  const uint16_t src = get_be16(p + ihl), dst = get_be16(p + ihl + 2);
  if (src != kTelemetryPort && dst != kTelemetryPort) return TunPath::Bulk;
  const uint8_t* u = p + ihl + 8;
  const bool crsf_rc = n >= ihl + 8 + 3 && (u[0] == 0xC8 || u[0] == 0xEE || u[0] == 0xEA) && u[2] == 0x16;
  return ground && dst == kTelemetryPort && crsf_rc && n <= kRcMaxPacket ? TunPath::Rc : TunPath::Telemetry;
}

// D38, --tun-udp: the ground's end of the tunnel without a TUN interface. An
// app's UDP payload becomes the packet wbn0 would carry, 10.5.0.2:14550 ->
// 10.5.0.1:14550 (UDP checksum 0, which IPv4 allows), written in front of it.
constexpr size_t kUdpWrap = 28;  // IPv4 header (no options) + UDP header
inline void udp_wrap(uint8_t* p, size_t payload) {
  const size_t total = kUdpWrap + payload;
  const uint8_t h[kUdpWrap] = {0x45, 0, uint8_t(total >> 8), uint8_t(total), 0, 0, 0x40, 0, 64, 17, 0, 0,
                               10,   5, 0,                   2,             10, 5, 0,    1,
                               uint8_t(kTelemetryPort >> 8), uint8_t(kTelemetryPort),
                               uint8_t(kTelemetryPort >> 8), uint8_t(kTelemetryPort),
                               uint8_t((payload + 8) >> 8), uint8_t(payload + 8), 0, 0};
  std::memcpy(p, h, kUdpWrap);
  uint32_t sum = 0;
  for (size_t i = 0; i < 20; i += 2) sum += get_be16(p + i);
  while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
  p[10] = uint8_t(~sum >> 8);
  p[11] = uint8_t(~sum);
}
// The camera's packet for the app: the payload of a whole IPv4/UDP packet to
// 10.5.0.2 from or to port 14550 (its telemetry, whatever port wbn_rc sends
// to); false for anything else, which has no way to the app.
inline bool udp_unwrap(const uint8_t* p, size_t n, const uint8_t** payload, size_t* len) {
  if (n < kUdpWrap || p[0] != 0x45 || p[9] != 17 || ((p[6] & 0x3F) | p[7]) != 0) return false;  // fragments too
  if (!(p[16] == 10 && p[17] == 5 && p[18] == 0 && p[19] == 2)) return false;
  const size_t total = get_be16(p + 2);
  if (total < kUdpWrap || total > n || get_be16(p + 24) != total - 20) return false;
  if (get_be16(p + 20) != kTelemetryPort && get_be16(p + 22) != kTelemetryPort) return false;
  *payload = p + kUdpWrap;
  *len = total - kUdpWrap;
  return true;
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
  // Microseconds from the last take() until `bytes` would fit (0: now).
  uint64_t wait_us(size_t bytes) const {
    return tokens_ >= double(bytes) ? 0 : uint64_t((double(bytes) - tokens_) * 8e6 / rate_) + 1;
  }
  uint64_t last_us() const { return t_us_; }

 private:
  double rate_, burst_, tokens_;
  uint64_t t_us_ = 0;
  bool have_t_ = false;
};

// D32: the caps. Bulk 500 kbit/s; port 14550 its own 200 kbit/s; 4 KiB each.
constexpr uint32_t kTunCapBps = 500000, kTelemetryCapBps = 200000, kTunBurst = 4096;
constexpr size_t kTunHeld = 16;  // packets a cap holds before it drops (operator, 2026-11-22)

// A cap that queues, then drops (operator, 2026-11-22): a packet over the
// rate waits, oldest first, and leaves as the bucket refills; only a packet
// that finds kTunHeld waiting is dropped. A pure drop at a 4 KiB burst held
// TCP to about a third of the cap (BENCH 2026-11-22 D32).
class Shaper {
 public:
  Shaper(uint32_t rate_bps, uint32_t burst) : b_(rate_bps, burst) {}
  // False: the queue was full and the packet is dropped.
  bool push(std::vector<uint8_t> p) {
    if (q_.size() >= kTunHeld) return false;
    q_.push_back(std::move(p));
    return true;
  }
  // Hands `out` every held packet the bucket allows now, oldest first.
  template <class F>
  void release(uint64_t now_us, F&& out) {
    while (!q_.empty() && b_.take(q_.front().size(), now_us)) {
      out(std::move(q_.front()));
      q_.pop_front();
    }
  }
  // When the oldest held packet will fit; 0: nothing held.
  uint64_t due_us() const { return q_.empty() ? 0 : b_.last_us() + b_.wait_us(q_.front().size()); }
  size_t held() const { return q_.size(); }

 private:
  TokenBucket b_;
  std::deque<std::vector<uint8_t>> q_;
};

// Creates and configures the TUN interface `wbn0`: camera (role 0) 10.5.0.1,
// ground (role 1) 10.5.0.2, /30, MTU 1400, IPv6 and multicast off, up. A non-blocking fd,
// or -1 and *err. Needs root (CAP_NET_ADMIN).
int open_tun(uint8_t role, std::string* err);

}  // namespace now
