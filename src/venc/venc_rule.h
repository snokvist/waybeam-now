// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_venc's rule, without sockets (ARCHITECTURE D40): what venc should be
// set to, from the capacity statements now_link sends (docs/WIRE.md §9).
// Plain C; tests/venc_test.cpp.
//
// - video0.bitrate is the link's cap (D14, D39): the last one a statement
//   gave, up or down (D44; an older now_link says 0 while down, which changes
//   nothing). Before the first cap venc's own bitrate is left alone.
// - outgoing.max_payload_size is the mode's standard datagram, 1400 bytes
//   in the 8 mode, 2200 in the 12 mode and 900 in the range mode: each
//   mode's air is counted with its size (ARCHITECTURE §3), so a value set
//   elsewhere must not stand.
// - outgoing.fec, only when asked to follow the link: on while the link is
//   down (blind video has no retries, D23), off once it has been up for the
//   hold-off without a break. A link that flaps faster keeps FEC on. Always
//   on in the range mode (D44): about 10 datagrams a frame, for FEC.
// - The range mode's frame rate (D44): venc runs a sensor mode that holds
//   kVencRangeFps; on leaving it, and at start outside it (`restore`), the
//   mode for venc's saved video0.fps, which a pinned mode never rewrites.
//   venc_pick_mode() picks; wbn_venc pins it last, after the live fields.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "now/statement.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { kVencFecHoldS = 10 /* ARCHITECTURE §9 */, kVencRangeFps = 50 /* D44 */ };

// The standard datagram for this bitrate: the range mode's at its cap, the
// 12 mode's above 8000 kbit/s, else the 8 mode's, which also holds before
// the first cap.
static inline int venc_payload(uint32_t bitrate_kbps) {
  return bitrate_kbps == NOW_CAP_4_KBPS ? 900 : bitrate_kbps > NOW_CAP_8_KBPS ? 2200 : 1400;
}

typedef struct {
  uint32_t bitrate_kbps;  // wanted video0.bitrate; 0: venc's own is left alone
  int fec;                // wanted outgoing.fec: 1 on, 0 off, -1 venc's own is left alone
  uint64_t up_since_us;   // when the link came up; 0 while it is down
  uint64_t fec_hold_us;   // how long the link is up before FEC goes off
  int restore;            // the sensor mode for venc's saved fps is still to be pinned (D44)
} venc_rule;

// `fec_auto`: FEC follows the link; it starts on, since a camera boots blind.
static inline void venc_rule_init(venc_rule* r, int fec_auto, unsigned fec_hold_s) {
  r->bitrate_kbps = 0;
  r->fec = fec_auto ? 1 : -1;
  r->up_since_us = 0;
  r->fec_hold_us = (uint64_t)fec_hold_s * 1000000u;
  r->restore = 1;  // at start: a range mode that ended while wbn_venc was not running
}

static inline int venc_rule_range(const venc_rule* r) { return r->bitrate_kbps == NOW_CAP_4_KBPS; }

// A statement received at now_us. 1 when a wanted value changed.
static inline int venc_rule_statement(venc_rule* r, int up, uint32_t cap_kbps, uint64_t now_us) {
  const uint32_t bitrate = r->bitrate_kbps;
  const int fec = r->fec;
  if (cap_kbps == NOW_CAP_8_KBPS || cap_kbps == NOW_CAP_12_KBPS || cap_kbps == NOW_CAP_4_KBPS)
    r->bitrate_kbps = cap_kbps;  // any other is not now_link's
  if (bitrate == NOW_CAP_4_KBPS && !venc_rule_range(r)) r->restore = 1;
  if (!up) r->up_since_us = 0;
  else if (!r->up_since_us) r->up_since_us = now_us ? now_us : 1;
  if (fec >= 0)
    r->fec = !up || venc_rule_range(r) || (fec && (now_us < r->up_since_us || now_us - r->up_since_us < r->fec_hold_us));
  return r->bitrate_kbps != bitrate || r->fec != fec;
}

// The frame rate to hold venc's sensor mode to: kVencRangeFps in the range
// mode, `saved_fps` while a restore is pending, else 0 (the mode is left alone).
static inline unsigned venc_rule_fps(const venc_rule* r, unsigned saved_fps) {
  return venc_rule_range(r) ? (unsigned)kVencRangeFps : r->restore ? saved_fps : 0;
}

// One of venc's sensor modes (/api/v1/modes).
typedef struct {
  int index, width, height, min_fps, max_fps;
} venc_mode;

// The mode to run for `fps`: the running one if its range holds it, else the
// first with the running one's capture size that does; -1: none, or the
// running one is not listed (leave it).
static inline int venc_pick_mode(const venc_mode* m, size_t n, int running, unsigned fps) {
  const venc_mode* run = NULL;
  for (size_t i = 0; i < n; i++)
    if (m[i].index == running) run = &m[i];
  if (!run) return -1;
  if (run->min_fps <= (int)fps && (int)fps <= run->max_fps) return running;
  for (size_t i = 0; i < n; i++)
    if (m[i].width == run->width && m[i].height == run->height && m[i].min_fps <= (int)fps && (int)fps <= m[i].max_fps)
      return m[i].index;
  return -1;
}

#ifdef __cplusplus
}
#endif
