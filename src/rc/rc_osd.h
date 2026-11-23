// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_rc's own OSD (the camera control modes, coordination
// specs/cross/2026-11-23-camera-control-modes): what the RC owner sends, what
// the camera's now_link and venc report locally, and what wbn_rc measures,
// drawn as MSP DisplayPort for wbn_osd's UDP input.
// No sockets and no clock of its own: wbn_rc feeds it and sends what
// rc_osd_tick returns.
//
//   row 0   v-31 L100  ^-38                  12.6V   DN: the ground's LINK_STATISTICS;
//   row 1   RC 100HZ           VID 100FPS 8.4MBPS     UP: now_link's report; battery
//   row 2   LINK RETRIES                     CH 44    from a CRSF device on the UART
//   row 9              RC LOST                        red, blinking (wbn_osd blinks it)
//   row 18  A1500 E1500 T1000 R1500                   sticks, AETR, microseconds
//   row 19  5:2000 6:1000 7:1500 8:1500               (hidden with --no-sticks)
//
// v ^ L V are glyphs of the Betaflight font the camera ships (RC_OSD_SYM_*).
// Colour is the font page and marks states only: red for RC LOST, a link
// that is down and a silent encoder; amber for a degraded link.
// DN, RC and the sticks need RC; UP, the link line, CH and VID do not. A
// screen is sent when it changes, and again every second so a restarted
// wbn_osd gets it back.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "crsf_fwd.h"
#include "now/report.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
  RC_OSD_COLS = 53,             // DP_COLS_DEFAULT: wbn_osd runs with --grid 53x20 in the modes
  RC_OSD_LOST_US = 250000,      // no RC this long: RC LOST
  RC_OSD_STALE_US = 2000000,    // anything older: "--" or hidden
  RC_OSD_RESEND_US = 1000000,
  RC_OSD_MAX = 1024,            // one screen's datagram, at most
  RC_OSD_VIDEO_PORT = 5602,     // venc's RTP sidecar (coordination protocols/rtp-sidecar.md)
  // Glyphs of the Betaflight font (Betaflight osd_symbols.h names).
  RC_OSD_SYM_RSSI = 0x01,
  RC_OSD_SYM_VOLT = 0x06,
  RC_OSD_SYM_UP = 0x75,         // SYM_ARROW_SMALL_UP
  RC_OSD_SYM_DOWN = 0x76,       // SYM_ARROW_SMALL_DOWN
  RC_OSD_SYM_LQ = 0x7B,         // SYM_LINK_QUALITY
  // Font pages: 0 white, 2 amber, 3 red.
  RC_OSD_AMBER = 2,
  RC_OSD_RED = 3,
};

// The sidecar SUBSCRIBE: magic "RTPS", version 1, type 1, 2 pad
// (waybeam-hub src/rtp_sidecar_wire.h). wbn_rc sends it every 2 s.
extern const uint8_t rc_osd_subscribe[8];

typedef struct {
  uint64_t rate_us, rate_n;  // the start of the rate window, and the RC count then
  unsigned hz;               // RC frames per second over the last window
  uint16_t bat_dv;           // the last BATTERY_SENSOR voltage, 0.1 V
  uint64_t bat_us, bat_n;
  now_report rep;            // now_link's last link report
  uint64_t rep_us, rep_n;
  uint64_t vid_n, vid_bytes, vid_us;  // venc's sidecar frames: count, bytes, the last one's time
  uint64_t vid_rate_n, vid_rate_bytes;
  unsigned fps, kbps;
  uint64_t local_bad;        // local datagrams that are neither a report nor a frame
  int no_sticks;             // --no-sticks: rows 18 and 19 stay empty
  uint8_t last[RC_OSD_MAX];  // the last screen's datagram (the change test)
  size_t last_len;
  uint64_t sent_us, sent;
} rc_osd;

// A frame from the UART (wbn_rc's telemetry): BATTERY_SENSOR is kept.
void rc_osd_telemetry(rc_osd* o, const uint8_t* f, size_t n, uint64_t now_us);
// A datagram from the local socket: now_link's link report or a venc sidecar
// FRAME, told apart by their magic.
void rc_osd_local(rc_osd* o, const uint8_t* p, size_t n, uint64_t now_us);
// The screen for now: its datagram in out (RC_OSD_MAX bytes), or 0 when
// nothing needs sending.
size_t rc_osd_tick(rc_osd* o, const rc_seen* s, uint64_t now_us, uint8_t* out);

#ifdef __cplusplus
}
#endif
