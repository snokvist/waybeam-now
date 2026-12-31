// SPDX-License-Identifier: GPL-2.0-only
// `now_link --capabilities` and the range rule (D47), without the radio.
#include <string>

#include "../src/capabilities.h"
#include "check.h"

using namespace now;

int main() {
  // The rule's figures as D47 gives them.
  CHECK(range_aifs_us(1) == 50 && range_aifs_us(10) == 113 && range_aifs_us(15) == 148 && range_aifs_us(20) == 183);
  const KnownAdapter *au = known_adapter(0x0bda, 0x8812), *cu = known_adapter(0x0bda, 0xc812),
                     *t3u = known_adapter(0x2357, 0x012d), *mt = known_adapter(0x0e8d, 0x7612);
  CHECK(au && cu && t3u && mt && !known_adapter(0x0bda, 0x0000) && !known_adapter(0, 0));  // 0:0: an fd: adapter
  if (!(au && cu && t3u && mt)) return check_done("capabilities");
  CHECK(range_km_max(*au) == 0 && range_km_max(*cu) == 20 && range_km_max(*t3u) == 20 && range_km_max(*mt) == 15);
  CHECK(!au->fast_ack && !t3u->fast_ack && cu->fast_ack && mt->fast_ack);  // D48
  for (const uint16_t pid : {0xa81a, 0xf72b}) {  // the camera's two chips
    const KnownAdapter* c = known_adapter(0x0bda, pid);
    CHECK(c && range_km_max(*c) == 20 && c->fast_ack && !c->ground_only);
  }
  CHECK(mt->ground_only && !au->ground_only);                              // D10
  for (const auto& a : kAdapters) CHECK(a.camera_only == (a.pid == 0xf72b) && !(a.camera_only && a.ground_only));  // D10: hears no LDPC

  const std::string j = capabilities_json();
  auto has = [&](const char* s) { return j.find(s) != std::string::npos; };
  CHECK(has("{\"features\":[\"range_km\"") && has("],\"channels\":[36,40,") && has(",161,165],"));  // 165 is the last
  CHECK(has("\"modes\":[8000,12000,4000,\"auto\",\"auto60\",1500],"));
  CHECK(has("\"rungs_kbps\":[4000,6000,8000,12000,18000],\"range_km_max\":20,"));
  CHECK(has("{\"vidpid\":\"2357:0138\",\"model\":\"RTL8812BU\",\"chip\":\"RTL8822B\",\"name\":\"TP-Link Archer T3U Plus\","
            "\"aifs_max_us\":220,\"range_km_max\":20,\"fast_ack\":false,\"ground_only\":false,\"camera_only\":false,\"widths\":[20,10]},"));
  CHECK(j.ends_with("\"aifs_max_us\":151,\"range_km_max\":15,\"fast_ack\":true,\"ground_only\":true,\"camera_only\":false,\"widths\":[20]}]}"));
  CHECK(has("\"per_s\"") && has("\"view_only_why\"") && has("\"mute\"") && has("0bda:b812"));
  return check_done("capabilities");
}
