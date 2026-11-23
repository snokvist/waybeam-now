// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_rc's own OSD (the camera control modes, coordination
// specs/cross/2026-11-23-camera-control-modes): what the RC owner sends and
// what wbn_rc measures, drawn as MSP DisplayPort for wbn_osd's UDP input.
// No sockets and no clock of its own: wbn_rc calls rc_osd_tick and sends what
// it returns.
//
//   row 0   DN -45DBM 98%          BAT 12.6V   the ground's LINK_STATISTICS; battery
//   row 1   RC 100HZ                            from a CRSF device on the UART
//   row 9              RC LOST                  blinking (wbn_osd blinks it)
//   row 18  A1500 E1500 T1000 R1500             sticks, AETR, microseconds
//   row 19  5:2000 6:1000 7:1500 8:1500
//
// Blank before any RC. A screen is sent when it changes, and again every
// second so a restarted wbn_osd gets it back.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "crsf_fwd.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
  RC_OSD_COLS = 53,             // DP_COLS_DEFAULT: wbn_osd runs with --grid 53x20 in the modes
  RC_OSD_LOST_US = 250000,      // no RC this long: RC LOST
  RC_OSD_STALE_US = 2000000,    // link stats or battery this old: "--" / hidden
  RC_OSD_RESEND_US = 1000000,
  RC_OSD_MAX = 1024,            // one screen's datagram, at most
};

typedef struct {
  uint64_t rate_us, rate_n;  // the start of the RC rate window
  unsigned hz;               // RC frames in the last whole second
  uint16_t bat_dv;           // the last BATTERY_SENSOR voltage, 0.1 V
  uint64_t bat_us, bat_n;
  uint8_t last[RC_OSD_MAX];  // the last screen's datagram (the change test)
  size_t last_len;
  uint64_t sent_us, sent;
} rc_osd;

// A frame from the UART (wbn_rc's telemetry): BATTERY_SENSOR is kept.
void rc_osd_telemetry(rc_osd* o, const uint8_t* f, size_t n, uint64_t now_us);
// The screen for now: its datagram in out (RC_OSD_MAX bytes), or 0 when
// nothing needs sending.
size_t rc_osd_tick(rc_osd* o, const rc_seen* s, uint64_t now_us, uint8_t* out);

#ifdef __cplusplus
}
#endif
