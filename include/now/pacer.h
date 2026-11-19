// SPDX-License-Identifier: GPL-2.0-or-later
// The airtime model of docs/ARCHITECTURE.md §3 and the pacer of §5.2.
//
// Airtime of one ACKed frame: HT-mixed preamble (36 µs) + data symbols at the
// MCS (one stream, 20 MHz, BCC, long GI: 4 µs) + SIFS (16) + legacy ACK at
// 6 Mbit/s (44) + DIFS (34) + mean backoff (7.5 slots x 9 = 67.5). The fixed
// part is the doc's 197.5 µs. An estimate, not a measurement: cell 2 checks it.
#pragma once
#include <cstddef>
#include <cstdint>

namespace now {

// Data bits per OFDM symbol, HT MCS0..7, 20 MHz, one stream.
constexpr uint32_t kNdbps20[8] = {26, 52, 78, 104, 156, 208, 234, 260};
constexpr double kFixedOverheadUs = 36 + 16 + 44 + 34 + 67.5;

// `mpdu_bytes` is what the PSDU carries (the doc's table uses headers +
// payload, 36 + 1400). An unknown MCS is modelled as MCS0.
inline double airtime_us(size_t mpdu_bytes, uint8_t mcs) {
  const uint32_t ndbps = kNdbps20[mcs < 8 ? mcs : 0];
  const uint64_t bits = 16 + 8 * uint64_t(mpdu_bytes) + 6;  // service + PSDU + tail
  const uint64_t symbols = (bits + ndbps - 1) / ndbps;
  return kFixedOverheadUs + 4.0 * double(symbols);
}

// §5.2: each frame is handed over no sooner than the modelled airtime of the
// one before it, with a burst of two. `busy_until` is when the modelled air
// clears; a frame may go while at most one frame's worth is still ahead of it.
class Pacer {
 public:
  bool ready(uint64_t now_us) const { return busy_until_us_ <= now_us + last_us_; }

  // Every frame handed to the radio goes through here, receipts and control
  // included, so DATA is paced around the air they take.
  void sent(uint64_t now_us, double airtime) {
    const uint64_t a = uint64_t(airtime + 0.5);
    busy_until_us_ = (busy_until_us_ > now_us ? busy_until_us_ : now_us) + a;
    last_us_ = a;
  }

  // Earliest time ready() can turn true.
  uint64_t next_us() const { return busy_until_us_ > last_us_ ? busy_until_us_ - last_us_ : 0; }

 private:
  uint64_t busy_until_us_ = 0;
  uint64_t last_us_ = 0;
};

}  // namespace now
