// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_venc's rule, without sockets (ARCHITECTURE D40): what venc should be
// set to, from the capacity statements now_link sends (docs/WIRE.md §9).
// Plain C; tests/venc_test.cpp.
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

enum { kVencStatementLen = 16, kVencBigPayload = 2200, kVencFecHoldS = 10 /* ARCHITECTURE §9 */ };

// 1 with *up and *cap_kbps filled for a version 1 statement, else 0.
static inline int venc_statement(const uint8_t* p, size_t n, int* up, uint32_t* cap_kbps) {
  if (n != kVencStatementLen || p[0] != 0x57 || p[1] != 0x4E || p[2] != 1 || p[3] > 1) return 0;
  *up = p[3];
  *cap_kbps = (uint32_t)p[4] | (uint32_t)p[5] << 8 | (uint32_t)p[6] << 16 | (uint32_t)p[7] << 24;
  return 1;
}

typedef struct {
  uint32_t bitrate_kbps;  // wanted video0.bitrate
  int fec;                // wanted outgoing.fec: 1 on, 0 off, -1 venc's own is left alone
  uint64_t up_since_us;   // when the link came up; 0 while it is down
  uint64_t fec_hold_us;   // how long the link is up before FEC goes off
} venc_rule;

// `cap_kbps`: the camera's stored mode. `fec_auto`: FEC follows the link;
// it starts on, since a camera boots blind.
static inline void venc_rule_init(venc_rule* r, uint32_t cap_kbps, int fec_auto, unsigned fec_hold_s) {
  r->bitrate_kbps = cap_kbps;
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
static inline unsigned venc_payload_min(uint32_t bitrate_kbps) { return bitrate_kbps > 8000 ? kVencBigPayload : 0; }

#ifdef __cplusplus
}
#endif
