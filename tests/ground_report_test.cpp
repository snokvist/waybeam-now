// SPDX-License-Identifier: GPL-2.0-or-later
// A ground's rates and view-only reason (src/ground_report.h). The first
// figures are now-studio's own test of the code this replaces.
#include <string>

#include "../src/ground_report.h"
#include "check.h"

using namespace now;

int main() {
  const LiveTotals a{0, 1000, 200, 0, 0, 1000, 1000, -50000, 1000};
  const LiveTotals b{750, 1750, 350, 15, 0, 1750, 1740, -87500, 1750};
  const LiveTotals c{1000, 2000, 400, 25, 1, 2000, 1985, -102500, 2000};
  {  // the last second, and the newest interval under "now"
    LiveRates r;
    r.add(a);
    CHECK(r.json().empty());
    r.add(b), r.add(c);
    CHECK(r.json() ==
          "{\"received\":1000.00,\"fec_recovered\":25.00,\"fec_failed\":1.00,\"lost\":15.00,\"lost_pct\":1.50,\"fec_pct\":3.12,"
          "\"rssi_dbm\":-52.50,\"now\":{\"received\":1000.00,\"fec_recovered\":40.00,\"fec_failed\":4.00,\"lost\":20.00,"
          "\"lost_pct\":2.00,\"fec_pct\":5.00,\"rssi_dbm\":-60.00}}");
  }
  {  // under half a second: nothing yet
    LiveRates r;
    LiveTotals e = b;
    e.t_ms = 400;
    r.add(a), r.add(e);
    CHECK(r.json().empty());
  }
  {  // "now" skips a sample under 40 ms old
    LiveRates r;
    LiveTotals e = b;
    e.t_ms = 970;
    r.add(a), r.add(e), r.add(c);
    CHECK(r.json().ends_with("\"now\":{" + rates_json(a, c) + "}}"));
  }
  {  // the window follows: after 3 s of samples 50 ms apart it spans the last second only
    LiveRates r;
    LiveTotals s;
    for (int i = 0; i <= 60; i++) {
      s.t_ms = uint64_t(i) * 50;
      s.rv += i > 40 ? 5 : 50;
      r.add(s);
    }
    CHECK(r.json().starts_with("{\"received\":100.00,"));
  }
  {  // no basis: left out, never 0. A fresh receiver, a restarted camera, silence.
    LiveTotals f = a, g = c;
    f.rh = f.ru = 0;
    CHECK(rates_json(f, c).find("lost") == std::string::npos);
    g.rh = g.ru = 10;
    CHECK(rates_json(a, g).find("lost") == std::string::npos && rates_json(a, g).find("rssi_dbm") != std::string::npos);
    LiveTotals h = a;
    h.t_ms = 1000;
    CHECK(rates_json(a, h) == "\"received\":0.00,\"fec_recovered\":0.00,\"fec_failed\":0.00,\"lost\":0.00");
    CHECK(rates_json(a, a).empty());
  }
  // View only: another ground first, then another key; our own frames are not another ground's.
  auto why = [](uint8_t ago, KeyMatch km, bool ours) { const char* w = view_only_why(ago, km, ours); return std::string(w ? w : ""); };
  CHECK(why(0, KeyMatch::Ours, false) == "other_ground" && why(40, KeyMatch::Other, false) == "other_ground");
  CHECK(why(41, KeyMatch::Ours, false).empty() && why(255, KeyMatch::None, false).empty() && why(255, KeyMatch::Unknown, false).empty());
  CHECK(why(255, KeyMatch::Other, false) == "other_key" && why(0, KeyMatch::Other, true) == "other_key");
  CHECK(why(0, KeyMatch::Ours, true).empty());
  return check_done("ground_report");
}
