// SPDX-License-Identifier: GPL-2.0-or-later
// The link health report (operator, 2026-11-21): one verdict per second, from
// counters this end already keeps plus the chip's TX reports (Adapter::Counters
// txr_*). Pure: no clock, no I/O. It only reports. Nothing in the link acts on
// it (D2; D23 acts on link-down alone).
//
// A sample holds cumulative counters at one instant; assess() judges the
// interval between two samples. A counter that went down (a peer restart
// resets the receiver's) counts as no change for that interval.
#pragma once
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

#include "now/report.h"

namespace now {

struct HealthSample {
  bool link_up = false;
  bool view_only = false;  // a ground that never transmits (--mute): judged by what it hears
  uint64_t rcpt_n = 0;     // the peer's receipts heard, by the ear too
  // What this end sends (judged from the peer's receipts, WIRE §8):
  uint64_t delivered = 0, lost = 0;
  // The chip's TX reports, unicast only:
  uint64_t txr_n = 0, txr_airings = 0, txr_retry_drops = 0, txr_expired = 0;
  // Host-side drops of video before it reached the radio (§5.2):
  uint64_t expired_video = 0, overflow_video = 0;
  // Video read from venc, and times the sender emptied its socket (D37, D42).
  uint64_t video_in = 0, drains = 0;
  // What this end receives: the receiver's own counters (WIRE §7) and the
  // largest gap between the peer's receipts in the interval.
  uint64_t rx_highest = 0, rx_unique = 0;
  uint64_t rx_video = 0;  // video datagrams delivered to the application
  int64_t rssi_sum = 0;   // over the frames heard from the peer
  uint64_t rssi_n = 0;
  uint32_t rcpt_gap_max_ms = 0;
};

enum HealthReason : uint32_t {
  kHealthDown = 1u << 0,        // the peer does not hear this end (§5.5); view only: nothing heard from it
  kHealthTxLost = 1u << 1,      // the peer's receipts count lost frames (over kHealthLossPct)
  kHealthRetries = 1u << 2,     // more than kHealthAiringsMax attempts per frame
  kHealthChipDrops = 1u << 3,   // frames dropped in the chip: retry limit or lifetime
  kHealthHostDrops = 1u << 4,   // video dropped before the radio (deadline or full queue), or a second that never emptied venc's socket (D37)
  kHealthRxLost = 1u << 5,      // this end saw gaps in the peer's frame counter (over kHealthLossPct)
  kHealthReceiptGap = 1u << 6,  // a receipt gap longer than kHealthReceiptGapMs
  kHealthScan = 1u << 7,        // this end scanned during the second (D31): down by design
  kHealthJump = 1u << 8,        // a synced jump was under way (D32): down by design
};

inline constexpr double kHealthAiringsMax = 1.5;        // healthy links measure 1.00–1.06
inline constexpr uint32_t kHealthReceiptGapMs = 100;    // four receipts (WIRE §8 tail loss)
// Lost frames up to this share of the second's frames are not a reason
// (operator 2026-11-23): venc's FEC rebuilds them, and a busy channel loses a
// few every second (ch 64, 2026-11-23: 0.2-0.9 % with clean video).
inline constexpr uint64_t kHealthLossPct = 1;

struct Health {
  enum class Verdict : uint8_t { Good, Degraded, Down };
  Verdict verdict = Verdict::Down;
  uint32_t reasons = 0;
  // Per interval:
  uint64_t tx_delivered = 0, tx_lost = 0, rx_video = 0, rx_lost = 0, chip_drops = 0, host_drops = 0;
  double airings_per_frame = 0;  // 0: no TX reports in the interval
  double rssi_dbm = 0;           // 0: nothing heard from the peer
};

// Frames the peer sent and this end never heard between two samples of the
// receiver's highest and unique. The first frame a fresh receiver hears sets
// `highest` (WIRE §8), and a peer restart resets both: nullopt unless both
// samples are of one run. The health page's graph (src/health_http.cpp,
// point()) repeats this rule.
inline std::optional<uint64_t> rx_lost_between(uint64_t highest0, uint64_t unique0, uint64_t highest1, uint64_t unique1) {
  if (highest0 == 0 || highest1 < highest0 || unique1 < unique0) return std::nullopt;
  const uint64_t sent = highest1 - highest0, heard = unique1 - unique0;
  return sent > heard ? sent - heard : 0;
}

inline Health assess(const HealthSample& a, const HealthSample& b) {
  auto d = [](uint64_t x0, uint64_t x1) { return x1 > x0 ? x1 - x0 : 0; };
  Health h;
  h.tx_delivered = d(a.delivered, b.delivered);
  h.tx_lost = d(a.lost, b.lost);
  h.rx_video = d(a.rx_video, b.rx_video);
  if (b.rssi_n > a.rssi_n) h.rssi_dbm = double(b.rssi_sum - a.rssi_sum) / double(b.rssi_n - a.rssi_n);
  h.chip_drops = d(a.txr_retry_drops, b.txr_retry_drops) + d(a.txr_expired, b.txr_expired);
  h.host_drops = d(a.expired_video, b.expired_video) + d(a.overflow_video, b.overflow_video);
  h.rx_lost = rx_lost_between(a.rx_highest, a.rx_unique, b.rx_highest, b.rx_unique).value_or(0);
  const uint64_t n = d(a.txr_n, b.txr_n);
  if (n) h.airings_per_frame = double(d(a.txr_airings, b.txr_airings)) / double(n);

  // View only: no camera hears this end by design, so down is a second with no
  // frame of its own, the ear's included.
  const bool down = b.view_only ? b.rssi_n == a.rssi_n && b.rx_unique == a.rx_unique && b.rcpt_n == a.rcpt_n : !b.link_up;
  if (down) h.reasons |= kHealthDown;
  auto lossy = [](uint64_t lost, uint64_t frames) { return lost * 100 > frames * kHealthLossPct; };
  if (lossy(h.tx_lost, h.tx_delivered + h.tx_lost)) h.reasons |= kHealthTxLost;
  if (h.airings_per_frame > kHealthAiringsMax) h.reasons |= kHealthRetries;
  if (h.chip_drops) h.reasons |= kHealthChipDrops;
  // D37: video, but venc's socket never emptied: venc is stalling or cutting frames.
  const bool backlog = d(a.video_in, b.video_in) && !d(a.drains, b.drains);
  if (h.host_drops || backlog) h.reasons |= kHealthHostDrops;
  if (lossy(h.rx_lost, d(a.rx_highest, b.rx_highest))) h.reasons |= kHealthRxLost;
  if (b.rcpt_gap_max_ms > kHealthReceiptGapMs) h.reasons |= kHealthReceiptGap;
  h.verdict = down ? Health::Verdict::Down : h.reasons ? Health::Verdict::Degraded : Health::Verdict::Good;
  return h;
}

// D29, for the page: no key; waiting (link down); peer has no key (its
// receipts carry nonce 0); key mismatch (its receipts' check says another
// key, D34; or, from a peer that sends no check, tags failed this second and
// none verified); ok (control verified within the last 5 s); idle (none
// arrived: this end cannot tell whether the peer accepts what it sends).
inline const char* control_status(bool has_psk, bool link_up, bool peer_nonce, bool other_key, uint64_t bad_this_sec,
                                  uint64_t ok_this_sec, uint64_t secs_since_ok) {
  if (!has_psk) return "no key";
  if (!link_up) return "waiting";
  if (!peer_nonce) return "peer has no key";
  if (other_key || (bad_this_sec && !ok_this_sec)) return "key mismatch";
  return secs_since_ok < 5 ? "ok" : "idle";
}

inline const char* verdict_name(Health::Verdict v) {
  return v == Health::Verdict::Good ? "good" : v == Health::Verdict::Degraded ? "degraded" : "down";
}

// The second's link report (WIRE §12) for wbn_rc's OSD: the RSSI rounded,
// never 0 for a second that heard something (0 means none heard).
inline now_report report_of(const Health& h, uint8_t channel) {
  now_report r{};
  if (h.rssi_dbm != 0) r.rssi_dbm = int8_t(std::lround(std::fmin(-1.0, std::fmax(-128.0, h.rssi_dbm))));
  r.channel = channel;
  r.reasons = uint16_t(h.reasons);
  return r;
}

// The reasons as a JSON array of names, e.g. ["tx_lost","retries"].
inline std::string reasons_json(uint32_t r) {
  static const char* const kNames[] = {"down", "tx_lost", "retries", "chip_drops",
                                       "host_drops", "rx_lost", "receipt_gap", "scan", "jump"};
  std::string s = "[";
  for (unsigned i = 0; i < sizeof kNames / sizeof kNames[0]; i++)
    if (r & (1u << i)) s += std::string(s.size() > 1 ? "," : "") + "\"" + kNames[i] + "\"";
  return s + "]";
}

}  // namespace now
