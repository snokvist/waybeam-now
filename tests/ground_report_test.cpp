// SPDX-License-Identifier: GPL-2.0-only
// A ground's rates and view-only reason (src/ground_report.h). The first
// figures are now-studio's own test of the code this replaces, but fec_pct,
// which counts the recovered datagrams in its base here.
#include <string>

#include "../src/ground_report.h"
#include "check.h"
#include "now/link.h"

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
          "{\"received\":1000.00,\"fec_recovered\":25.00,\"fec_failed\":1.00,\"lost\":15.00,\"lost_pct\":1.50,\"fec_pct\":3.03,"
          "\"rssi_dbm\":-52.50,\"now\":{\"received\":1000.00,\"fec_recovered\":40.00,\"fec_failed\":4.00,\"lost\":20.00,"
          "\"lost_pct\":2.00,\"fec_pct\":4.76,\"rssi_dbm\":-60.00}}");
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
  {  // a stall starts the window over: its rates are never spread over the gap
    LiveRates r;
    LiveTotals s;
    for (int i = 0; i < 20; i++) s.t_ms += 50, s.rv += 50, r.add(s);
    s.t_ms += 5000, r.add(s);
    CHECK(r.json().empty());
    for (int i = 0; i < 12; i++) s.t_ms += 50, s.rv += 50, r.add(s);
    CHECK(r.json().starts_with("{\"received\":1000.00,"));
  }
  {  // no basis: left out, never 0. A fresh receiver, a restarted camera, silence.
    LiveTotals f = a, g = c;
    f.rh = f.ru = 0;
    CHECK(rates_json(f, c).find("lost") == std::string::npos);
    g.rh = g.ru = 10;
    CHECK(rates_json(a, g).find("lost") == std::string::npos && rates_json(a, g).find("rssi_dbm") != std::string::npos);
    LiveTotals h = a;
    h.t_ms = 1000;
    CHECK(rates_json(a, h) == "\"received\":0.00,\"fec_recovered\":0.00,\"fec_failed\":0.00");  // an outage: nothing known of loss
    CHECK(rates_json(a, a).empty());
  }
  // View only: another ground first, then another key. Our own epoch is not another ground.
  auto why = [](uint8_t ago, uint32_t holds, KeyMatch km) { return std::string(view_only_why(holds_other_ground(ago, holds, 33), km)); };
  CHECK(why(0, 22, KeyMatch::Ours) == "other_ground" && why(40, 22, KeyMatch::Other) == "other_ground");
  CHECK(why(41, 22, KeyMatch::Ours) == "none" && why(255, 0, KeyMatch::None) == "none" && why(255, 0, KeyMatch::Unknown) == "none");
  CHECK(why(255, 0, KeyMatch::Other) == "other_key" && why(0, 33, KeyMatch::Other) == "other_key");
  CHECK(why(0, 33, KeyMatch::Ours) == "none");
  {  // held through a camera's receipts that name only us, then let go
    OtherGround o;
    CHECK(!o.now(1000000));
    o.on_receipt(1000000, 0, 33, 33), o.on_receipt(1000000, 41, 22, 33);
    CHECK(!o.now(1000000));
    o.on_receipt(2000000, 0, 22, 33);
    for (uint64_t t = 2025000; t < 9000000; t += 25000) o.on_receipt(t, 0, 33, 33);
    CHECK(o.now(2000000) && o.now(6999999) && !o.now(7000000));
  }
  // A view-only ground beside a linked one: the camera's control is tagged for
  // the other, with this ground's own key or with none, and is not lost video.
  for (const bool keyed : {true, false}) {
    LinkConfig c;
    c.psk = Psk{1};
    c.link_id = 0x5742, c.epoch = 11, c.ctl_nonce = 5;
    Link cam(c);
    c.role = 1, c.epoch = 22, c.ctl_nonce = 6;
    Link pilot(c);
    c.epoch = 33, c.ctl_nonce = 7;
    if (!keyed) c.psk.reset();
    Link viewer(c);
    HeardCount vc;
    uint64_t ms = 1000;
    auto deliver = [&](const std::vector<uint8_t>& f, bool lost = false) {
      pilot.on_frame(f.data(), f.size(), ms);
      if (lost) return;
      for (int copy = 0; copy < 2; copy++) {  // and a resend: counted once
        const auto r = viewer.on_frame(f.data(), f.size(), ms);
        vc.on_frame(r.v, f.data(), f.size(), viewer.receiver());
      }
    };
    auto beat = [&] {
      const auto p = pilot.receipt_frame();
      cam.on_frame(p.data(), p.size(), ms);
      deliver(cam.receipt_frame());
    };
    beat(), beat();
    uint32_t sent = 0;
    Handover h;
    auto send = [&](Stream s, bool lost = false) {
      cam.push(s, std::vector<uint8_t>(50, 1), ms);
      while (cam.next(ms, &h) == Link::Next::Frame) deliver(h.mpdu, lost), sent++;
    };
    for (int i = 0; i < 100; i++) {
      if (i % 5 == 0) send(Stream::Control);
      send(Stream::Video, i == 50);
      if (++ms % 25 == 0) beat();
    }
    const Receiver& r = viewer.receiver();
    CHECK(sent == 120 && pilot.receiver().unique() == 120);
    CHECK(r.highest() == 120 && r.unique() == 99);             // the receiver alone: 21 missing
    CHECK(vc.highest(r) == 120 && vc.unique(r) == 119);        // the one frame really lost
    // One forged counter far ahead changes nothing; a camera that restarts counts from its own first frame.
    auto forged = [&](uint32_t epoch, uint32_t counter) {
      LinkHeader lh;
      lh.epoch = epoch, lh.counter = counter;
      const uint8_t body[20] = {};
      return build_mpdu(node_addr(0x5742, 1), node_addr(0x5742, 0), link_addr(0x5742), lh, body, sizeof body);
    };
    deliver(forged(11, 0xFFFFFFFF));
    CHECK(vc.highest(r) == 120 && vc.unique(r) == 119);
    deliver(forged(12, 3));
    CHECK(vc.highest(r) == 3 && vc.unique(r) == 1);
    deliver(cam.receipt_frame());  // back to the camera's own epoch
    CHECK(vc.highest(r) == 0 && vc.unique(r) == 0);
    beat();
    // Its link reads up from the other ground's traffic: why now_link overrides it.
    CHECK(viewer.sender().link_up(ms));
  }
  // §7.8: a count that stands on a forged `highest` goes back with it.
  {
    Receiver r(0x5742, 1);
    HeardCount hc;
    auto in = [&](uint8_t flags, uint32_t counter) {
      LinkHeader lh;
      lh.flags = flags, lh.epoch = 11, lh.counter = counter;
      const uint8_t body[20] = {};
      const auto f = build_mpdu(node_addr(0x5742, 1), node_addr(0x5742, 0), link_addr(0x5742), lh, body, sizeof body);
      hc.on_frame(r.on_frame(f.data(), f.size()), f.data(), f.size(), r);
    };
    in(kFlagVideo, 10), in(kFlagVideo, 5000000);
    in(0, 5000100);  // control for another ground, forged on top of it
    CHECK(hc.highest(r) == 5000100);
    for (uint32_t c = 11; c < 11 + Receiver::kDataRun; c++) in(kFlagVideo, c);
    CHECK(hc.highest(r) == 10 + Receiver::kDataRun);
    for (uint32_t k = 1; k <= 500; k++) in(0, 40 + k * 2000);  // climbing: never far from the last forged one
    CHECK(hc.highest(r) <= r.highest() + HeardCount::kAheadMax);
  }
  // No video for long, control for another ground all the while: none of it is lost when video returns.
  {
    Receiver r(0x5742, 1);
    HeardCount hc;
    auto in = [&](uint8_t flags, uint32_t counter) {
      LinkHeader lh;
      lh.flags = flags, lh.epoch = 11, lh.counter = counter;
      const uint8_t body[20] = {};
      const auto f = build_mpdu(node_addr(0x5742, 1), node_addr(0x5742, 0), link_addr(0x5742), lh, body, sizeof body);
      hc.on_frame(r.on_frame(f.data(), f.size()), f.data(), f.size(), r);
    };
    in(kFlagVideo, 1);
    for (uint32_t c = 2; c <= 10000; c++) in(0, c);
    in(kFlagVideo, 10001);
    CHECK(hc.highest(r) == 10001 && hc.unique(r) == 10001);
  }
  return check_done("ground_report");
}
