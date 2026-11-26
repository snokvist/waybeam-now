// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_venc's rule, without sockets (ARCHITECTURE D40): what venc should be
// set to, from the capacity statements now_link sends (docs/WIRE.md §9,
// now/statement.h). Plain C; tests/venc_test.cpp.
//
// - video0.bitrate is the link's cap (D14, D39): the camera's stored mode at
//   start, then the last cap a statement gave. A statement says 0 while the
//   link is down, and a camera boots blind, so 0 changes nothing.
// - outgoing.max_payload_size is at least 2200 in a mode above 8 Mbit/s: the
//   12 mode's air figures count on it (ARCHITECTURE §3). Never lowered.
// - outgoing.fec, only when asked to follow the link: on while the link is
//   down (blind video has no retries, D23), off once it has been up for the
//   hold-off without a break. A link that flaps faster keeps FEC on.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { kVencBigPayload = 2200, kVencFecHoldS = 10 /* ARCHITECTURE §9 */ };

// The modes' caps (link.h kModes; venc_test.cpp holds the two together).
static const uint32_t kVencCaps[] = {8000, 12000};
// A stored cap as now_link reads it: one of the modes', else the first.
static inline uint32_t venc_cap(uint32_t stored) {
  for (size_t i = 0; i < sizeof kVencCaps / sizeof kVencCaps[0]; i++)
    if (kVencCaps[i] == stored) return stored;
  return kVencCaps[0];
}

typedef struct {
  uint32_t bitrate_kbps;  // wanted video0.bitrate
  int fec;                // wanted outgoing.fec: 1 on, 0 off, -1 venc's own is left alone
  uint64_t up_since_us;   // when the link came up; 0 while it is down
  uint64_t fec_hold_us;   // how long the link is up before FEC goes off
} venc_rule;

// `stored_cap`: the state directory's `cap`, 0 without one. `fec_auto`: FEC
// follows the link; it starts on, since a camera boots blind.
static inline void venc_rule_init(venc_rule* r, uint32_t stored_cap, int fec_auto, unsigned fec_hold_s) {
  r->bitrate_kbps = venc_cap(stored_cap);
  r->fec = fec_auto ? 1 : -1;
  r->up_since_us = 0;
  r->fec_hold_us = (uint64_t)fec_hold_s * 1000000u;
}

// A statement received at now_us. 1 when a wanted value changed.
static inline int venc_rule_statement(venc_rule* r, int up, uint32_t cap_kbps, uint64_t now_us) {
  const uint32_t bitrate = r->bitrate_kbps;
  const int fec = r->fec;
  if (cap_kbps) r->bitrate_kbps = cap_kbps;
  if (!up) r->up_since_us = 0;
  else if (!r->up_since_us) r->up_since_us = now_us ? now_us : 1;
  if (fec >= 0) r->fec = !up || (fec && now_us - r->up_since_us < r->fec_hold_us);
  return r->bitrate_kbps != bitrate || r->fec != fec;
}

// The least outgoing.max_payload_size for this bitrate; 0: venc's own is left alone.
static inline unsigned venc_payload_min(uint32_t bitrate_kbps) { return bitrate_kbps > kVencCaps[0] ? kVencBigPayload : 0; }

#ifdef __cplusplus
}
#endif
