// SPDX-License-Identifier: GPL-2.0-only
// wbn_venc's rule (src/venc/venc_rule.h, ARCHITECTURE D40): the bitrate
// follows the stated cap and survives a link that is down, and FEC follows
// the link with its hold-off.
#include <algorithm>
#include <cmath>
#include "check.h"
#include "venc_rule.h"

int main() {
  const uint64_t s = 1000000;
  // The bitrate: nothing wanted before the first cap, whatever a statement's
  // 0 says (the link is down: a camera boots blind); a cap is taken at once,
  // and kept while down.
  {
    venc_rule r;
    venc_rule_init(&r, 0, kVencFecHoldS);
    CHECK(r.bitrate_kbps == 0 && r.fec == -1);
    CHECK(!venc_rule_statement(&r, 0, 0, NOW_MODE_UNKNOWN, 1 * s) && r.bitrate_kbps == 0);
    CHECK(venc_rule_statement(&r, 1, 12000, NOW_MODE_UNKNOWN, 2 * s) && r.bitrate_kbps == 12000);
    CHECK(venc_rule_statement(&r, 1, 8000, NOW_MODE_UNKNOWN, 3 * s) && r.bitrate_kbps == 8000);
    CHECK(!venc_rule_statement(&r, 0, 0, NOW_MODE_UNKNOWN, 4 * s) && r.bitrate_kbps == 8000);
    CHECK(venc_rule_statement(&r, 1, 12000, NOW_MODE_UNKNOWN, 5 * s) && r.bitrate_kbps == 12000);
    // The payload: each mode's standard datagram, the 8 mode's before any cap.
    CHECK(venc_payload(0, 0, 25) == 1400 && venc_payload(8000, 0, 25) == 1400 && venc_payload(12000, 0, 25) == 2200);
    // The 8 and 12 modes' sizes are the mode's alone, whatever venc's parity;
    // the range mode's follows it, as auto's does (D44, D46).
    CHECK(venc_payload(8000, 0, 50) == 1400 && venc_payload(12000, 0, 50) == 2200);
    CHECK(venc_payload(4000, 0, 25) == 833 && venc_payload(4000, 0, 33) == 783 && venc_payload(4000, 0, 0) == 1042);
    // Only the modes' caps are taken: anything else on the socket is not now_link's.
    CHECK(!venc_rule_statement(&r, 1, 4000000, NOW_MODE_UNKNOWN, 6 * s) && !venc_rule_statement(&r, 1, 9000, NOW_MODE_UNKNOWN, 7 * s) && r.bitrate_kbps == 12000);
    CHECK(r.fec == -1);  // not asked to follow the link: never touched, up for any time
    CHECK(!venc_rule_statement(&r, 1, 12000, NOW_MODE_UNKNOWN, 60 * s) && r.fec == -1);
  }
  // FEC following the link: on at start (a camera boots blind) and while
  // down; off once the link has been up 10 s without a break; on again the
  // moment it goes down.
  {
    venc_rule r;
    venc_rule_init(&r, 1, kVencFecHoldS);
    CHECK(r.fec == 1);
    CHECK(!venc_rule_statement(&r, 0, 0, NOW_MODE_UNKNOWN, 1 * s) && r.fec == 1);
    CHECK(venc_rule_statement(&r, 1, 8000, NOW_MODE_UNKNOWN, 2 * s) && r.fec == 1);  // up: the first cap, and the hold-off starts
    CHECK(!venc_rule_statement(&r, 1, 8000, NOW_MODE_UNKNOWN, 11 * s) && r.fec == 1);
    CHECK(venc_rule_statement(&r, 1, 8000, NOW_MODE_UNKNOWN, 12 * s) && r.fec == 0);  // 10 s up
    CHECK(!venc_rule_statement(&r, 1, 8000, NOW_MODE_UNKNOWN, 100 * s) && r.fec == 0);
    CHECK(venc_rule_statement(&r, 0, 0, NOW_MODE_UNKNOWN, 101 * s) && r.fec == 1);  // down: on at once
    // Flapping faster than the hold-off: FEC stays on, with no change to write.
    int changes = 0;
    for (uint64_t t = 102; t < 200; t++) changes += venc_rule_statement(&r, t % 8 != 0, 8000, NOW_MODE_UNKNOWN, t * s);
    CHECK(changes == 0 && r.fec == 1);
    for (uint64_t t = 200; t < 203; t++) changes += venc_rule_statement(&r, 1, 8000, NOW_MODE_UNKNOWN, t * s);
    CHECK(changes == 0 && r.fec == 1);  // the last break was t = 192: up since 193, 9 s at 202
    for (uint64_t t = 203; t < 215; t++) changes += venc_rule_statement(&r, 1, 8000, NOW_MODE_UNKNOWN, t * s);
    CHECK(changes == 1 && r.fec == 0);
    // A mode change while up does not restart the hold-off.
    CHECK(venc_rule_statement(&r, 1, 12000, NOW_MODE_UNKNOWN, 215 * s) && r.fec == 0 && r.bitrate_kbps == 12000);
  }
  // A clock that reads 0 when the link comes up does not skip the hold-off.
  {
    venc_rule r;
    venc_rule_init(&r, 1, kVencFecHoldS);
    CHECK(venc_rule_statement(&r, 1, 8000, NOW_MODE_UNKNOWN, 0) && r.fec == 1);
    CHECK(!venc_rule_statement(&r, 1, 8000, NOW_MODE_UNKNOWN, 9 * s) && r.fec == 1);
    CHECK(venc_rule_statement(&r, 1, 8000, NOW_MODE_UNKNOWN, 11 * s) && r.fec == 0);
  }
  // D44, the range mode: its cap is taken while the link is down too (a
  // camera switched or booted into it blind), FEC stays on however long the
  // link is up, and leaving it puts FEC back on the hold-off.
  {
    venc_rule r;
    venc_rule_init(&r, 1, kVencFecHoldS);
    CHECK(venc_rule_statement(&r, 0, 4000, NOW_MODE_UNKNOWN, 1 * s) && r.bitrate_kbps == 4000 && r.fec == 1 && venc_rule_range(&r));
    CHECK(!venc_rule_statement(&r, 1, 4000, NOW_MODE_UNKNOWN, 2 * s) && !venc_rule_statement(&r, 1, 4000, NOW_MODE_UNKNOWN, 100 * s) && r.fec == 1);
    CHECK(venc_rule_statement(&r, 1, 8000, NOW_MODE_UNKNOWN, 101 * s) && r.fec == 0 && r.bitrate_kbps == 8000);  // up 99 s: off at once
    // Not following the link: FEC left alone in the range mode too.
    venc_rule_init(&r, 0, kVencFecHoldS);
    CHECK(venc_rule_statement(&r, 1, 4000, NOW_MODE_UNKNOWN, 1 * s) && r.fec == -1);
  }
  // D46, auto (a version 2 statement's mode): every rung's cap is taken with
  // its own datagram, 12 a frame at 50 fps; the 50 fps pin and FEC hold for
  // the whole of auto, at any rung and however long the link is up; leaving
  // auto puts the fixed mode's datagram back, and the pin with it.
  {
    venc_rule r;
    venc_rule_init(&r, 1, kVencFecHoldS);
    const uint8_t A = NOW_MODE_AUTO;
    CHECK(venc_rule_statement(&r, 0, 4000, A, 1 * s) && r.auto_mode && r.bitrate_kbps == 4000 && venc_rule_range(&r));
    CHECK(venc_payload(r.bitrate_kbps, r.auto_mode, 25) == 833);
    const int sizes[NOW_RUNGS] = {833, 1250, 1667, 2500, 3750};
    for (int g = 0; g < NOW_RUNGS; g++) {
      venc_rule_statement(&r, 1, now_rungs[g].cap_kbps, A, (2 + uint64_t(g)) * s);
      CHECK(r.bitrate_kbps == now_rungs[g].cap_kbps && venc_payload(r.bitrate_kbps, r.auto_mode, 25) == sizes[g]);
      CHECK(r.fec == 1 && venc_rule_range(&r));
    }
    CHECK(!venc_rule_statement(&r, 1, 18000, A, 100 * s) && r.fec == 1);  // up 98 s: FEC still on
    CHECK(!venc_rule_statement(&r, 1, 9000, A, 101 * s) && r.bitrate_kbps == 18000);  // not a rung
    // Out of auto to the 12 mode, up for a long time: its own datagram, FEC off at once, no pin.
    CHECK(venc_rule_statement(&r, 1, 12000, 1, 102 * s) && !r.auto_mode && r.fec == 0 && !venc_rule_range(&r));
    CHECK(venc_payload(r.bitrate_kbps, r.auto_mode, 25) == 2200);
    // The same cap in auto and out of it: the mode alone is a change (the datagram and the pin).
    CHECK(venc_rule_statement(&r, 1, 12000, A, 103 * s) && r.auto_mode && venc_payload(12000, 1, 25) == 2500);
    // 6000 and 18000 are auto's alone: outside it, not now_link's.
    CHECK(!venc_rule_statement(&r, 1, 6000, 0, 104 * s) && r.bitrate_kbps == 12000 && r.auto_mode);
  }
  // AUTO 60 (mode 4, D46 2026-12-15): the same cap and FEC as AUTO 50,
  // held at 60 fps, and the datagram is the size for 6 video packets a
  // 60 fps frame. A switch between the two autos is a change, even at a
  // cap both have.
  {
    venc_rule r;
    venc_rule_init(&r, 1, kVencFecHoldS);
    const uint8_t A = NOW_MODE_AUTO, H = NOW_MODE_AUTO60;
    CHECK(r.auto_fps == kVencRangeFps && !venc_rule_hold_fps(&r));  // no cap yet: nothing held
    CHECK(venc_rule_statement(&r, 1, 6000, A, 1 * s) && venc_rule_hold_fps(&r) == kVencRangeFps);
    CHECK(venc_rule_statement(&r, 1, 6000, H, 2 * s) && venc_rule_hold_fps(&r) == kVencAuto60Fps);  // same cap
    CHECK(!venc_rule_statement(&r, 1, 6000, H, 3 * s));  // nothing new
    CHECK(venc_rule_range(&r) && r.fec == 1 && r.auto_mode);
    for (int g = 0; g < NOW_RUNGS; g++) {
      venc_rule_statement(&r, 1, now_rungs[g].cap_kbps, H, (100 + uint64_t(g)) * s);
      CHECK(venc_rule_hold_fps(&r) == 60 && r.fec == 1 && r.bitrate_kbps == now_rungs[g].cap_kbps);
      // 6 a frame at 60 fps: a slice with a quarter to spare, up to venc's largest (the two top rungs).
      const int video_a_frame = int(now_rungs[g].cap_kbps) * 1000 / 8 / 60 * 100 / 133;  // bytes, at 33 % parity
      const int p = venc_rule_payload(&r, 33);
      CHECK(g < 3 ? (video_a_frame * 5 / 4 + p / 2) / p == 6 : p == kVencPayloadMax);
    }
    CHECK(venc_rule_payload(&r, 0) == kVencPayloadMax && venc_rule_payload(&r, 100) == kVencPayloadMax);  // rung 5: venc's largest at any parity
    r.bitrate_kbps = 8000;
    CHECK(venc_rule_payload(&r, 33) == 2611 && venc_rule_payload(&r, 25) == 2778);  // rung 3: follows the parity
    r.bitrate_kbps = 4000;
    CHECK(venc_rule_payload(&r, 33) == 1305 && venc_rule_payload(&r, 25) == 1389);  // rung 1
    r.bitrate_kbps = 6000;
    CHECK(venc_rule_fec_pct(&r) == kVencAuto60FecPct && venc_rule_payload(&r, kVencAuto60FecPct) == 1958);  // rung 2, 33 % (2026-12-15)
    {
      // The datagram budget (kVencMaxDatagramsPerS) on every rung of both autos, with venc's packing:
      // each slice in ceil(slice / payload) datagrams, parity pct of the frame's bytes in payload-sized
      // datagrams, at least one.
      auto per_s = [](uint32_t cap, unsigned pct, unsigned fps, int payload) {
        const double frame = cap * 1000.0 / 8 / fps * 100 / (100 + pct), slice = frame / double(kVencSlices);
        const double video = double(kVencSlices) * std::ceil(slice / payload), parity = std::max(1.0, frame * pct / 100 / payload);
        return (video + parity) * fps;
      };
      for (int g = 0; g < NOW_RUNGS; g++) {
        const uint32_t cap = now_rungs[g].cap_kbps;
        CHECK(per_s(cap, kVencFecPctDefault, kVencRangeFps, venc_frame_payload(cap, kVencFecPctDefault)) <= double(kVencMaxDatagramsPerS));
        const int p = venc_frame_payload_at(cap, kVencAuto60FecPct, kVencAuto60Fps, kVencAuto60Pkts);
        CHECK(per_s(cap, kVencAuto60FecPct, kVencAuto60Fps, p) <= double(kVencMaxDatagramsPerS));
      }
    }
    CHECK(venc_rule_statement(&r, 1, 6000, A, 200 * s) && venc_rule_payload(&r, 25) == 1250);  // back to 50: venc_payload's
    CHECK(!venc_rule_fec_pct(&r));  // AUTO 50: venc's own parity
    // The range mode holds 50 whatever auto ran at; a static mode holds nothing.
    CHECK(venc_rule_statement(&r, 1, 4000, H, 201 * s) && venc_rule_hold_fps(&r) == 60);
    CHECK(venc_rule_statement(&r, 1, 4000, 2, 202 * s) && !r.auto_mode && venc_rule_hold_fps(&r) == kVencRangeFps);
    CHECK(venc_rule_payload(&r, 25) == 833 && !venc_rule_fec_pct(&r));  // the range mode: its own size, venc's parity
    CHECK(venc_rule_statement(&r, 1, 8000, 0, 203 * s) && !venc_rule_hold_fps(&r) && venc_rule_payload(&r, 25) == 1400);
  }
  // D44, D46: the range mode's and auto's datagram follows venc's FEC parity:
  // 12 video packets a frame at 50 fps (6 slices in two, a quarter to spare),
  // parity on top. At venc's default 25 % it is now_rungs' size; never under
  // 700 or over 3780.
  {
    for (int g = 0; g < NOW_RUNGS; g++) CHECK(venc_frame_payload(now_rungs[g].cap_kbps, 25) == now_rungs[g].payload);
    CHECK(venc_frame_payload(8000, 0) == 2083);   // FEC off: the whole cap is video
    CHECK(venc_frame_payload(8000, 33) == 1566);  // more parity, less video, a smaller datagram
    CHECK(venc_frame_payload(8000, 50) == 1389);
    CHECK(venc_frame_payload(4000, 50) == 700);   // 694: the floor
    CHECK(venc_frame_payload(4000, 60) == 700);   // 651
    CHECK(venc_frame_payload(18000, 20) == 3780); // 3906: venc's largest with FEC on
    CHECK(venc_payload(8000, 1, 50) == 1389 && venc_payload(9000, 1, 50) == 2200);  // not a rung: the fixed rule
    // The video still comes in two per slice across 5..60 %: each slice
    // (cap / (1 + p) / 50 / 6) is over one datagram and at most two.
    for (int g = 0; g < NOW_RUNGS; g++)
      for (unsigned p = 5; p <= 60; p++) {
        const double slice = now_rungs[g].cap_kbps * 1000.0 / 8 / 50 / 6 / (1 + p / 100.0);
        const int size = venc_frame_payload(now_rungs[g].cap_kbps, p);
        CHECK(slice > size && slice <= 2 * size);
      }
  }
  // D44: the range mode is the 4000 cap, up or down; 8 and 12 are not.
  {
    venc_rule r;
    venc_rule_init(&r, 1, kVencFecHoldS);
    CHECK(!venc_rule_range(&r));
    CHECK(venc_rule_statement(&r, 0, 4000, NOW_MODE_UNKNOWN, 1 * s) && venc_rule_range(&r));
    CHECK(venc_rule_statement(&r, 1, 12000, NOW_MODE_UNKNOWN, 2 * s) && !venc_rule_range(&r));
    CHECK(venc_rule_statement(&r, 1, 8000, NOW_MODE_UNKNOWN, 3 * s) && !venc_rule_range(&r));
  }
  // venc_pick_mode against venc 0.94.0's IMX662 table: for 50, mode 6 from
  // the 94 mode and from itself; for 60 (AUTO 60), mode 1; an older table,
  // or an unlisted mode: -1; a Star6E range keeps its mode when the rate
  // divides its top, else the first that takes it, of another capture size
  // when its own has none.
  {
    const venc_mode imx662[] = {{0, 1920, 1080, 30, 30},   {1, 1920, 1080, 60, 60},  {2, 1920, 1080, 90, 90},
                                {3, 1920, 1080, 100, 100}, {4, 1920, 1080, 95, 95}, {5, 1920, 1080, 94, 94},
                                {6, 1920, 1080, 50, 50}};
    CHECK(venc_pick_mode(imx662, 7, 5, 50, 0) == 6 && venc_pick_mode(imx662, 7, 1, 50, 0) == 6 && venc_pick_mode(imx662, 7, 6, 50, 0) == 6);
    CHECK(venc_pick_mode(imx662, 6, 5, 50, 0) == -1);  // venc 0.93.0: no 50
    CHECK(venc_pick_mode(imx662, 7, 9, 50, 0) == -1);  // not listed
    CHECK(venc_pick_mode(imx662, 7, 5, 60, 0) == 1 && venc_pick_mode(imx662, 7, 6, 60, 0) == 1 && venc_pick_mode(imx662, 7, 1, 60, 0) == 1);
    const venc_mode imx335[] = {{0, 2592, 1944, 30, 30}, {1, 2560, 1440, 45, 45}};
    CHECK(venc_pick_mode(imx335, 2, 0, 50, 0) == -1);
    const venc_mode imx415[] = {{0, 3840, 2160, 1, 30}, {1, 1920, 1080, 1, 90}};  // Star6E: 90 and 30 hold 45 and 30 evenly, not 50
    CHECK(venc_pick_mode(imx415, 2, 1, 50, 0) == -1 && venc_pick_mode(imx415, 2, 0, 50, 0) == -1 && venc_pick_mode(imx415, 2, 1, 100, 0) == -1);
    CHECK(venc_pick_mode(imx415, 2, 1, 45, 0) == 1 && venc_pick_mode(imx415, 2, 0, 45, 0) == -1 && venc_pick_mode(imx415, 2, 0, 45, 1) == 1);
    // venc_fps_held: a range with 50 an exact divisor of its top (Star6E); a
    // fixed rate, or a top 50 does not divide, is left alone.
    const venc_mode star6e_imx335[] = {{0, 2560, 1920, 3, 30}, {1, 2560, 1920, 3, 60}, {3, 2176, 1224, 3, 100},
                                       {5, 1600, 900, 3, 144}, {6, 1280, 720, 3, 150}};
    CHECK(!venc_fps_held(&star6e_imx335[0], 50) && !venc_fps_held(&star6e_imx335[1], 50) && venc_fps_held(&star6e_imx335[2], 50));
    CHECK(!venc_fps_held(&star6e_imx335[3], 50) && venc_fps_held(&star6e_imx335[4], 50));
    CHECK(!venc_fps_held(&imx662[6], 50) && !venc_fps_held(&imx662[3], 50));  // the CV610's fixed 50 and 100
    // AUTO 60 on Star6E (.119's table, 2026-12-15): mode 3's top of 100 does not hold 60 evenly, so from it
    // the pick is mode 1, 2560x1920 at 60, held live (mode 4's 120 holds it too, when venc runs that).
    // The CV610's fixed 60 is its own.
    const venc_mode s119[] = {{0, 2560, 1920, 3, 30}, {1, 2560, 1920, 3, 60}, {2, 2560, 1440, 3, 90},
                              {3, 2176, 1224, 3, 100}, {4, 1920, 1080, 3, 120}, {5, 1600, 900, 3, 144}};
    CHECK(venc_pick_mode(s119, 6, 3, 60, 1) == 1 && venc_pick_mode(s119, 6, 1, 60, 1) == 1 && venc_pick_mode(s119, 6, 0, 60, 1) == 1);
    CHECK(venc_pick_mode(s119, 6, 4, 60, 1) == 4 && venc_pick_mode(s119, 6, 1, 50, 0) == -1 && venc_pick_mode(s119, 6, 3, 50, 0) == 3);
    CHECK(venc_pick_mode(s119, 6, 3, 60, 0) == -1 && venc_pick_mode(s119, 6, 4, 50, 0) == -1);  // the 50 hold keeps the capture size
    CHECK(venc_fps_held(&s119[1], 60) && venc_fps_held(&s119[4], 60) && !venc_fps_held(&s119[3], 60) && !venc_fps_held(&s119[2], 60));
    CHECK(!venc_fps_held(&imx662[1], 60) && venc_mode_takes(&imx662[1], 60) && !venc_mode_takes(&imx662[3], 60));
    const venc_mode above[] = {{0, 1920, 1080, 60, 100}};  // a range that starts above 50
    CHECK(!venc_fps_held(&above[0], 50) && venc_fps_held(&above[0], 100));
  }
  // venc_parse_modes: venc 0.94.0's CV610 answer as .142 gave it (2026-11-28),
  // and a Star6E-like one with two pads that reuse indices: the selected pad's only.
  {
    const char cv610[] =
        "{\"ok\":true,\"data\":{\"selected_pad\":0,\"selected_mode\":6,\"encode_width\":1280,\"encode_height\":720,"
        "\"pads\":[{\"pad\":0,\"modes\":[{\"index\":0,\"width\":1920,\"height\":1080,\"min_fps\":30,\"max_fps\":30,"
        "\"desc\":\"1080p30 RAW12\",\"selected\":false},{\"index\":5,\"width\":1920,\"height\":1080,\"min_fps\":94,"
        "\"max_fps\":94,\"desc\":\"1080p94 RAW10\",\"selected\":false},{\"index\":6,\"width\":1920,\"height\":1080,"
        "\"min_fps\":50,\"max_fps\":50,\"desc\":\"1080p50 RAW10 fast readout\",\"selected\":true}]}]}}";
    venc_mode m[16];
    int running = 0;
    CHECK(venc_parse_modes(cv610, m, 16, &running) == 3 && running == 6 && m[1].index == 5 && m[1].max_fps == 94 &&
          m[2].min_fps == 50);
    CHECK(venc_parse_modes(cv610, m, 2, &running) == 2);  // no more than room for
    const char star6e[] =
        "{\"ok\":true,\"data\":{\"selected_pad\":1,\"selected_mode\":0,\"pads\":[{\"pad\":0,\"modes\":[{\"index\":0,"
        "\"width\":3840,\"height\":2160,\"min_fps\":1,\"max_fps\":30}]},{\"pad\":1,\"modes\":[{\"index\":0,"
        "\"width\":1920,\"height\":1080,\"min_fps\":1,\"max_fps\":90}]}]}}";
    CHECK(venc_parse_modes(star6e, m, 16, &running) == 1 && running == 0 && m[0].width == 1920);
    CHECK(venc_parse_modes("{\"ok\":true,\"data\":{}}", m, 16, &running) == 0 && running == -1);
  }
  // The watchdog: a start only after kVencGoneS without a venc process, and
  // only while venc should run (pidfile, or a restart wbn_venc asked for);
  // one start per kVencStartS, kVencStartsMax until venc answers; a process
  // seen resets the wait, and the process list is read only when a start
  // could follow.
  {
    static int scans;
    auto gone = +[]() { return ++scans, 0; };
    auto runs = +[]() { return ++scans, 1; };
    venc_watch w = {0, 0, 0, 0, 0};
    CHECK(!venc_watch_tick(&w, 1, 100 * s, gone) && !venc_watch_tick(&w, 1, 104 * s, gone));  // 4 s gone
    CHECK(!venc_watch_tick(&w, 1, 104 * s + 500000, runs));                                    // back (a respawn's exec)
    CHECK(!venc_watch_tick(&w, 1, 105 * s, gone) && !venc_watch_tick(&w, 1, 109 * s, gone));  // the wait starts over
    CHECK(venc_watch_tick(&w, 1, 110 * s, gone) && w.starts == 1);                             // 5 s gone, pidfile: start
    scans = 0;
    CHECK(!venc_watch_tick(&w, 1, 116 * s, gone) && !venc_watch_tick(&w, 1, 139 * s, gone) && scans == 0);  // within 30 s: not even a look
    CHECK(!venc_watch_tick(&w, 1, 140 * s, gone) && venc_watch_tick(&w, 1, 145 * s, gone) && w.starts == 2);
    CHECK(!venc_watch_tick(&w, 1, 175 * s, gone) && venc_watch_tick(&w, 1, 180 * s, gone) && w.starts == 3);
    scans = 0;
    CHECK(!venc_watch_tick(&w, 1, 300 * s, gone) && !venc_watch_tick(&w, 1, 1000 * s, gone) && scans == 0);  // no more...
    w.starts = 0;                                                                                          // ...until venc answers
    CHECK(!venc_watch_tick(&w, 1, 1001 * s, gone) && venc_watch_tick(&w, 1, 1006 * s, gone));
    // No pidfile (a stop, or a Star6E/Maruko start) and nothing asked: never, and no scan.
    venc_watch v = {0, 0, 0, 0, 0};
    scans = 0;
    CHECK(!venc_watch_tick(&v, 0, 100 * s, gone) && !venc_watch_tick(&v, 0, 1000 * s, gone) && scans == 0);
    // No pidfile, but wbn_venc asked venc to restart: within 60 s of the ask.
    venc_watch a = {0, 100 * s, 0, 0, 0};
    CHECK(!venc_watch_tick(&a, 0, 101 * s, gone) && venc_watch_tick(&a, 0, 106 * s, gone));
    venc_watch late = {0, 100 * s, 0, 0, 0};
    CHECK(!venc_watch_tick(&late, 0, 155 * s, gone) && !venc_watch_tick(&late, 0, 160 * s, gone));  // 5 s gone at 160: too late
    // A start that failed removes the pidfile (CV610: venc gone at its 2 s
    // check): the run goes on to its cap while venc has not answered.
    venc_watch f = {0, 0, 0, 0, 1};
    CHECK(!venc_watch_tick(&f, 1, 100 * s, gone) && venc_watch_tick(&f, 1, 105 * s, gone));
    CHECK(!venc_watch_tick(&f, 0, 135 * s, gone) && venc_watch_tick(&f, 0, 140 * s, gone) && f.starts == 2);
    // An init script that writes a pidfile: a stop removes it, and a restart
    // asked a moment before must not undo that stop.
    venc_watch k = {0, 100 * s, 0, 0, 1};
    CHECK(!venc_watch_tick(&k, 0, 101 * s, gone) && !venc_watch_tick(&k, 0, 106 * s, gone));
  }
  {  // The 10 MHz mode: its cap is taken, FEC stays on, 30 fps is held, by a sensor mode of any size
     // (the CV610's mode 0), the datagram is one a slice, and venc's own parity stands.
    venc_rule r;
    venc_rule_init(&r, 1, 10);
    CHECK(venc_rule_statement(&r, 1, 1500, NOW_MODE_10MHZ, 1 * s) && r.bitrate_kbps == 1500 && !r.auto_mode && venc_rule_range(&r));
    CHECK(!venc_rule_statement(&r, 1, 1500, NOW_MODE_10MHZ, 100 * s) && r.fec == 1);
    CHECK(venc_rule_payload(&r, 25) == 1042 && venc_rule_payload(&r, 33) == 979);
    CHECK(venc_rule_hold_fps(&r) == 30 && venc_rule_fec_pct(&r) == 0);
    CHECK(venc_rule_statement(&r, 1, 8000, 0, 101 * s) && r.fec == 0 && venc_rule_payload(&r, 25) == 1400);
  }
  return check_done("venc");
}
