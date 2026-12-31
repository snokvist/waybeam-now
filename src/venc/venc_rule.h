// SPDX-License-Identifier: GPL-2.0-only
// wbn_venc's rule, without sockets (ARCHITECTURE D40): what venc should be
// set to, from the capacity statements now_link sends (docs/WIRE.md §9).
// Plain C; tests/venc_test.cpp.
//
// - video0.bitrate is the link's cap (D14, D39): the last one a statement
//   gave, up or down (D44; an older now_link says 0 while down, which changes
//   nothing). Before the first cap venc's own bitrate is left alone.
// - outgoing.max_payload_size is the mode's standard datagram, 1400 bytes
//   in the 8 mode and 2200 in the 12 mode: each mode's air is counted with
//   its size (ARCHITECTURE §3), so a value set elsewhere must not stand. In
//   the range mode and auto it is the size that cuts a frame into 12 video
//   packets at kVencRangeFps and venc's FEC parity (venc_frame_payload).
// - outgoing.fec, only when asked to follow the link: on while the link is
//   down (blind video has no retries, D23), off once it has been up for the
//   hold-off without a break. A link that flaps faster keeps FEC on. Always
//   on in the range mode (D44): about 10 datagrams a frame, for FEC.
// - The range mode's frame rate (D44): venc runs a sensor mode that holds
//   kVencRangeFps, picked by venc_pick_mode(). wbn_venc pins it last, after
//   the live fields, and puts venc's own sensor.mode back on leaving. A mode
//   whose rate is a range (Star6E) runs at kVencRangeFps through video0.fps
//   (venc_fps_held), set live and put back the same way.
// - The 10 MHz mode (NOW_CAP_10MHZ_KBPS): FEC always on as in the range mode, held at
//   kVenc10mhzFps the way AUTO 60 is held at its rate (a sensor mode of any size: the CV610's
//   mode 0), the datagram for kVenc10mhzPkts video packets a frame, one a slice.
// - Auto (D46), from a version 2 statement's mode: the bitrate is the rung's
//   cap and the datagram venc_frame_payload's, as in the range mode; FEC is
//   always on and the 50 fps hold (a sensor-mode pin, or a live video0.fps
//   on a range mode) kept, as in the range mode, for the whole of auto.
// - AUTO 60 (mode 4, D46 2026-12-15; AUTO 100 until that evening): the same
//   bitrate and FEC, held at 60 fps the same way (a sensor mode that holds
//   60: the CV610's mode 1, Star6E's IMX335 mode 1 with a live video0.fps).
//   The datagram is the size that cuts a 60 fps frame into kVencAuto60Pkts
//   video packets (venc_rule_payload), one for each of venc's slices: about
//   510 video and parity datagrams a second on rungs 1 to 4 and 860 on rung
//   5, whose datagram is at its 3780 byte top (measured, D46). Its FEC
//   parity is kVencAuto60FecPct
//   (venc_rule_fec_pct; operator, 2026-12-15): about 2 parity datagrams a
//   frame where venc's default 25 % gives 1.5 (BENCH 2026-12-14 measured 6 a
//   frame at 25 % weaker under loss than 10); venc's own is put back after.
//   Why 60 and not 100: the air, recorded as IQ (D46, 2026-12-15), costs
//   about 0.34 ms an airing beside its bytes, so at 100 fps the link held
//   68 to 76 % of it and a frame's 10 ms had 2.4 to 3.2 ms left, less than
//   one datagram's seven resends.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "now/statement.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { kVencFecHoldS = 10 /* ARCHITECTURE §9 */, kVencRangeFps = 50 /* D44 */ };
// AUTO 60: its frame rate, the video packets a frame its datagram is sized for, and its FEC parity percent.
enum { kVencAuto60Fps = 60, kVencAuto60Pkts = 6, kVencAuto60FecPct = 33 };
enum { kVenc10mhzFps = 30, kVenc10mhzPkts = 6 };  // the 10 MHz mode's
// The datagrams a second, parity included, no rung of either auto may need (operator, 2026-12-15:
// 1000 to 1200; above it the air slots go and the camera works hard). tests/venc_test.cpp holds
// every rung to it with venc's packing: a datagram never spans venc's kVencSlices slices, and
// parity is the percent of the frame's bytes in datagrams of the payload size, at least one.
enum { kVencMaxDatagramsPerS = 1000, kVencSlices = 6 };

// The range mode's and auto's datagram (D44, D46). kVencPayloadFloor: below it a datagram's fixed air
// cost (preamble, ACK, backoff) outweighs its bytes. kVencPayloadMax: venc's
// largest payload with FEC on. kVencFecPctDefault: venc's parity before
// outgoing.fecPercent (venc 0.96.24), when venc does not report one.
enum { kVencPayloadFloor = 700, kVencPayloadMax = 3780, kVencFecPctDefault = 25 };

// The rung (now_rungs) with this cap; NULL: none.
static inline const now_rung* venc_rung(uint32_t cap_kbps) {
  for (int i = 0; i < NOW_RUNGS; i++)
    if (now_rungs[i].cap_kbps == cap_kbps) return &now_rungs[i];
  return NULL;
}

// The range mode's and auto's datagram for a cap: 12 video packets a frame at
// kVencRangeFps, each of venc's 6 slices in two, with a quarter to spare for
// a slice that grows. FEC parity counts inside the cap, so the video is
// cap / (1 + p), p venc's parity percent (0 with FEC off): the size is
// cap / fps / 8 x 1.25 / (12 (1 + p)), rounded, within kVencPayloadFloor..
// kVencPayloadMax. At p = 25 it is an auto rung's now_rungs size (833 bytes
// at the range mode's 4000). Parity goes on top: about 12 + 12p datagrams a
// frame (15 at 25 %). venc_frame_payload_at: the same for `pkts` video
// packets a frame at `fps`.
static inline int venc_frame_payload_at(uint32_t cap_kbps, unsigned fec_pct, unsigned fps, unsigned pkts) {
  const uint64_t den = 8ull * fps * pkts * (100 + fec_pct);
  const uint64_t size = ((uint64_t)cap_kbps * 1000 * 125 + den / 2) / den;
  return size < kVencPayloadFloor ? kVencPayloadFloor : size > kVencPayloadMax ? kVencPayloadMax : (int)size;
}
static inline int venc_frame_payload(uint32_t cap_kbps, unsigned fec_pct) {
  return venc_frame_payload_at(cap_kbps, fec_pct, kVencRangeFps, 12);
}

// The standard datagram for this bitrate: in auto (a rung's cap) and the
// range mode (its cap), venc_frame_payload at `fec_pct`, venc's parity
// percent (0 with FEC off); else the 12 mode's above 8000 kbit/s, else the
// 8 mode's, which also holds before the first cap.
static inline int venc_payload(uint32_t bitrate_kbps, int auto_mode, unsigned fec_pct) {
  if (auto_mode ? venc_rung(bitrate_kbps) != NULL : bitrate_kbps == NOW_CAP_4_KBPS)
    return venc_frame_payload(bitrate_kbps, fec_pct);
  if (bitrate_kbps == NOW_CAP_10MHZ_KBPS) return venc_frame_payload_at(bitrate_kbps, fec_pct, kVenc10mhzFps, kVenc10mhzPkts);
  return bitrate_kbps > NOW_CAP_8_KBPS ? 2200 : 1400;
}

typedef struct {
  uint32_t bitrate_kbps;  // wanted video0.bitrate; 0: venc's own is left alone
  int auto_mode;          // the link is in auto (D46)
  int auto_fps;           // auto's frame rate, from the mode: kVencRangeFps (AUTO 50) or kVencAuto60Fps
  int fec;                // wanted outgoing.fec: 1 on, 0 off, -1 venc's own is left alone
  uint64_t up_since_us;   // when the link came up; 0 while it is down
  uint64_t fec_hold_us;   // how long the link is up before FEC goes off
} venc_rule;

// `fec_auto`: FEC follows the link; it starts on, since a camera boots blind.
static inline void venc_rule_init(venc_rule* r, int fec_auto, unsigned fec_hold_s) {
  r->bitrate_kbps = 0;
  r->auto_mode = 0;
  r->auto_fps = kVencRangeFps;
  r->fec = fec_auto ? 1 : -1;
  r->up_since_us = 0;
  r->fec_hold_us = (uint64_t)fec_hold_s * 1000000u;
}

// FEC stays on and the datagram is venc_frame_payload's: the range mode (D44) and auto (D46).
static inline int venc_rule_range(const venc_rule* r) {
  return r->auto_mode || r->bitrate_kbps == NOW_CAP_4_KBPS || r->bitrate_kbps == NOW_CAP_10MHZ_KBPS;
}
// The frame rate venc is held at: kVencRangeFps in the range mode, kVenc10mhzFps in
// the 10 MHz mode, auto's in auto; 0: none (venc's own stands).
static inline int venc_rule_hold_fps(const venc_rule* r) {
  return r->auto_mode ? r->auto_fps : r->bitrate_kbps == NOW_CAP_4_KBPS ? kVencRangeFps : r->bitrate_kbps == NOW_CAP_10MHZ_KBPS ? kVenc10mhzFps : 0;
}

// The FEC parity percent the rule sets: kVencAuto60FecPct in AUTO 60; 0:
// none (venc's own stands, and a kept one goes back).
static inline int venc_rule_fec_pct(const venc_rule* r) {
  return r->auto_mode && r->auto_fps == kVencAuto60Fps ? kVencAuto60FecPct : 0;
}

// The datagram the rule wants at `fec_pct`: venc_payload's, but on a rung of AUTO 60 the size for
// kVencAuto60Pkts video packets a 60 fps frame (kVencPayloadMax on the two top rungs).
static inline int venc_rule_payload(const venc_rule* r, unsigned fec_pct) {
  if (r->auto_mode && r->auto_fps == kVencAuto60Fps && venc_rung(r->bitrate_kbps))
    return venc_frame_payload_at(r->bitrate_kbps, fec_pct, kVencAuto60Fps, kVencAuto60Pkts);
  return venc_payload(r->bitrate_kbps, r->auto_mode, fec_pct);
}

// A statement received at now_us; `mode`, the link's (NOW_MODE_UNKNOWN from a
// version 1 statement). 1 when a wanted value changed.
static inline int venc_rule_statement(venc_rule* r, int up, uint32_t cap_kbps, uint8_t mode, uint64_t now_us) {
  const uint32_t bitrate = r->bitrate_kbps;
  const int fec = r->fec, was_auto = r->auto_mode, was_fps = r->auto_fps;
  const int is_auto = now_mode_auto(mode);
  if (is_auto ? venc_rung(cap_kbps) != NULL
              : cap_kbps == NOW_CAP_8_KBPS || cap_kbps == NOW_CAP_12_KBPS || cap_kbps == NOW_CAP_4_KBPS ||
                    cap_kbps == NOW_CAP_10MHZ_KBPS) {
    r->bitrate_kbps = cap_kbps;  // any other is not now_link's
    r->auto_mode = is_auto;
    if (is_auto) r->auto_fps = mode == NOW_MODE_AUTO60 ? (int)kVencAuto60Fps : (int)kVencRangeFps;
  }
  if (!up) r->up_since_us = 0;
  else if (!r->up_since_us) r->up_since_us = now_us ? now_us : 1;
  if (fec >= 0)
    r->fec = !up || venc_rule_range(r) || (fec && (now_us < r->up_since_us || now_us - r->up_since_us < r->fec_hold_us));
  return r->bitrate_kbps != bitrate || r->fec != fec || r->auto_mode != was_auto || r->auto_fps != was_fps;
}

// One of venc's sensor modes (/api/v1/modes).
typedef struct {
  int index, width, height, min_fps, max_fps;
} venc_mode;

// venc's /api/v1/modes answer: the modes of its selected pad into m (at most
// cap; a Star6E lists up to four pads), and its running mode (-1: not given).
// The number kept.
static inline size_t venc_parse_modes(const char* json, venc_mode* m, size_t cap, int* running) {
  int pad = 0;
  *running = -1;
  const char* p = strstr(json, "\"selected_mode\":");
  if (p) sscanf(p + 16, "%d", running);
  if ((p = strstr(json, "\"selected_pad\":"))) sscanf(p + 15, "%d", &pad);
  char key[32];
  snprintf(key, sizeof key, "{\"pad\":%d,\"modes\":[", pad);
  const char* end = (p = strstr(json, key)) ? strchr(p, ']') : NULL;
  if (!end) return 0;
  size_t n = 0;
  while (n < cap && (p = strstr(p + 1, "{\"index\":")) && p < end)
    n += sscanf(p, "{\"index\":%d,\"width\":%d,\"height\":%d,\"min_fps\":%d,\"max_fps\":%d", &m[n].index,
                &m[n].width, &m[n].height, &m[n].min_fps, &m[n].max_fps) == 5;
  return n;
}

// A sensor mode runs `fps` evenly: its fixed rate, or a range holding `fps`
// as an exact divisor of its top (Star6E: venc runs the sensor at the top
// and drops frames, so 60 from a top of 100 would come 10, 20, 20 ms apart).
static inline int venc_mode_takes(const venc_mode* m, int fps) {
  return m->min_fps <= fps && fps <= m->max_fps && m->max_fps % fps == 0;
}

// The sensor mode that holds `fps` (the range mode's and auto's hold) from
// `from`: it if it takes `fps` (venc_mode_takes), else the first with its
// capture size that does, else with `any_size` the first of any (AUTO 60:
// Star6E's IMX335 has 60 only at 2560x1920, mode 1; operator, 2026-12-15.
// The 50 fps hold never changes the capture size, D44); -1: none, or `from`
// is not listed (leave it).
static inline int venc_pick_mode(const venc_mode* m, size_t n, int from, int fps, int any_size) {
  const venc_mode* run = NULL;
  for (size_t i = 0; i < n; i++)
    if (m[i].index == from) run = &m[i];
  if (!run) return -1;
  if (venc_mode_takes(run, fps)) return from;
  for (size_t i = 0; i < n; i++)
    if (m[i].width == run->width && m[i].height == run->height && venc_mode_takes(&m[i], fps)) return m[i].index;
  for (size_t i = 0; any_size && i < n; i++)
    if (venc_mode_takes(&m[i], fps)) return m[i].index;
  return -1;
}

// D44 on Star6E: a sensor mode whose frame rate is a range that takes `fps`
// runs at it through video0.fps (venc drops frames from the sensor's rate,
// 100:50 on the SSC338Q's IMX335 mode 3; 100 is its top). A fixed rate (the
// CV610's 50..50 mode 6, 60..60 mode 1) is the sensor's own: left alone.
static inline int venc_fps_held(const venc_mode* m, int fps) { return m->min_fps < m->max_fps && venc_mode_takes(m, fps); }

// The watchdog (ARCHITECTURE D40, 2026-12-05): while venc does not answer,
// start it once no venc process has run for kVencGoneS, if venc should run:
// its pidfile is there, the watchdog started it and it has not answered since
// (a failed start removes the pidfile), or wbn_venc asked for a restart under
// kVencAskedS ago and has never seen a pidfile (an init script without one).
// One start per kVencStartS, kVencStartsMax until venc answers again.
enum { kVencGoneS = 5, kVencAskedS = 60, kVencStartS = 30, kVencStartsMax = 3 };

typedef struct {
  uint64_t gone_us;     // since when no venc process has run; 0: one runs, or not looked
  uint64_t asked_us;    // wbn_venc's last restart of venc (/api/v1/set or /restart); 0: none
  uint64_t started_us;  // the watchdog's last start; 0: none
  int starts;           // starts since venc last answered (the caller zeroes it then)
  int pidfile_seen;     // venc's init script writes one: an ask then means nothing
} venc_watch;

// One look while venc does not answer. `running` (a /proc scan) is asked
// only when a start could follow. 1: start venc now.
static inline int venc_watch_tick(venc_watch* w, int pidfile, uint64_t now_us, int (*running)(void)) {
  const uint64_t s = 1000000u;
  const int wanted = pidfile || w->starts || (!w->pidfile_seen && w->asked_us && now_us - w->asked_us < kVencAskedS * s);
  if (!wanted || w->starts >= kVencStartsMax || (w->started_us && now_us - w->started_us < kVencStartS * s) || running())
    return w->gone_us = 0, 0;
  if (!w->gone_us) w->gone_us = now_us ? now_us : 1;
  if (now_us - w->gone_us < kVencGoneS * s) return 0;
  w->starts++;
  w->started_us = now_us;
  w->gone_us = 0;
  return 1;
}

#ifdef __cplusplus
}
#endif
