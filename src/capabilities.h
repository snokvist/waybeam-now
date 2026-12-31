// SPDX-License-Identifier: GPL-2.0-only
// What a ground app needs to know before it starts now_link: the adapters,
// channels and modes it may offer, and the range rule (D47). An app reads it
// from `now_link --capabilities` (or now_link_capabilities(), in-process)
// instead of keeping a copy. No radio, no I/O.
//
// The adapter table is a list of USB ids for a picker, not a gate: now_link
// opens any VID:PID, and what a chip really applies is decided from
// devourer's AdapterCaps when it opens (src/radio.cpp). Keep the two alike.
// A USB id is not always one chip: devourer has met an RTL8812EU with the
// RTL8812AU's 0bda:8812. The `up` line's chip is the one that counts.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

#include "now/link.h"
#include "state.h"

namespace now {

struct KnownAdapter {
  uint16_t vid, pid;
  const char *model, *chip, *name;  // name: the product, "" for the chip vendor's own id
  int aifs_max_us;   // the longest --aifs for a ground on it (D47); 0: refused there
  bool fast_ack;     // takes --fast-ack (D48)
  bool ground_only;  // no chip lifetime, so never the camera (D10)
  bool camera_only = false;  // receives no LDPC, so never a ground (D10, D53)
  bool narrow = true;  // has a 10 MHz channel, for the 1500 kbit/s mode
};
inline constexpr int kAifsMaxUs = 220;  // over about 240 a ground meets a stock camera's own 250 (D47)
inline constexpr KnownAdapter kAdapters[] = {
    {0x0bda, 0x8812, "RTL8812AU", "RTL8812A", "", 0, false, false},
    {0x0bda, 0xb812, "RTL8812BU", "RTL8822B", "", kAifsMaxUs, false, false},
    {0x2357, 0x012d, "RTL8812BU", "RTL8822B", "TP-Link Archer T3U", kAifsMaxUs, false, false},
    {0x2357, 0x0138, "RTL8812BU", "RTL8822B", "TP-Link Archer T3U Plus", kAifsMaxUs, false, false},
    {0x0bda, 0xc812, "RTL8812CU", "RTL8822C", "", kAifsMaxUs, true, false},
    {0x0bda, 0xa81a, "RTL8812EU", "RTL8822E", "", kAifsMaxUs, true, false},
    {0x0bda, 0xf72b, "RTL8733BU", "RTL8733B", "", kAifsMaxUs, true, false, true},
    {0x0e8d, 0x7612, "MT7612U", "MT7612U", "", 151, true, true, false, false},  // whole slots, 15 at most
};

inline const KnownAdapter* known_adapter(uint16_t vid, uint16_t pid) {
  for (const auto& a : kAdapters)
    if (a.vid == vid && a.pid == pid) return &a;
  return nullptr;
}

// D47: a ground's AIFS for a range in km: 43 µs and 7 more for each km.
inline constexpr int kRangeKmMax = 20;
constexpr int range_aifs_us(int km) { return 43 + 7 * km; }
static_assert(range_aifs_us(kRangeKmMax) <= kAifsMaxUs);
// The longest whole range that fits the adapter's AIFS; 0: it takes none.
constexpr int range_km_max(const KnownAdapter& a) {
  return a.aifs_max_us ? std::min(kRangeKmMax, (a.aifs_max_us - range_aifs_us(0)) / 7) : 0;
}

// JSON arrays, shared with /scan: every channel, and every mode as /mode takes it.
inline std::string channels_json() {
  std::string s = "[";
  for (size_t k = 0; k < kNumChannels; k++) s += (k ? "," : "") + std::to_string(kChannels[k]);
  return s + "]";
}
inline std::string modes_json() {
  std::string s = "[";
  for (uint8_t k = 0; k < kNumModes; k++) s += (k ? "," : "") + mode_json(k);
  return s + "]";
}

// What this build has that an app cannot see otherwise, by name. Add one with
// each flag or /live key that an app must not assume.
inline constexpr const char* kFeatures[] = {"range_km", "per_s", "view_only_why", "mute", "set", "txpwr_auto"};

// One JSON object. Keys are only ever added; an app ignores those it does not know.
inline std::string capabilities_json() {
  std::string s = "{\"features\":[";
  for (const char* f : kFeatures) s += std::string(f == kFeatures[0] ? "" : ",") + "\"" + f + "\"";
  s += "],\"channels\":" + channels_json() + ",\"modes\":" + modes_json() + ",\"rungs_kbps\":[";
  for (int k = 0; k < NOW_RUNGS; k++) s += (k ? "," : "") + std::to_string(now_rungs[k].cap_kbps);
  s += "],\"range_km_max\":" + std::to_string(kRangeKmMax) + ",\"adapters\":[";
  bool first = true;
  for (const auto& a : kAdapters) {
    char b[320];
    std::snprintf(b, sizeof b,
                  "%s{\"vidpid\":\"%04x:%04x\",\"model\":\"%s\",\"chip\":\"%s\",\"name\":\"%s\",\"aifs_max_us\":%d,"
                  "\"range_km_max\":%d,\"fast_ack\":%s,\"ground_only\":%s,"
                  "\"camera_only\":%s,\"widths\":[%s]}",
                  first ? "" : ",", a.vid, a.pid, a.model, a.chip, a.name, a.aifs_max_us, range_km_max(a),
                  a.fast_ack ? "true" : "false", a.ground_only ? "true" : "false",
                  a.camera_only ? "true" : "false", a.narrow ? "20,10" : "20");
    s += b;
    first = false;
  }
  return s + "]}";
}

}  // namespace now
