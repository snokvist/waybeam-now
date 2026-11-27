// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_venc's rule, without sockets (ARCHITECTURE D40): what venc should be
// set to, from the capacity statements now_link sends (docs/WIRE.md §9).
// Plain C; tests/venc_test.cpp.
//
// - video0.bitrate is the link's cap (D14, D39): the last one a statement
//   gave. A statement says 0 while the link is down, which changes nothing;
//   before the first cap venc's own bitrate is left alone.
// - outgoing.max_payload_size is the mode's standard datagram, 1400 bytes
//   in the 8 mode and 2200 in the 12 mode: each mode's air is counted with
//   its size (ARCHITECTURE §3), so a value set elsewhere must not stand.
// - outgoing.fec, only when asked to follow the link: on while the link is
//   down (blind video has no retries, D23), off once it has been up for the
//   hold-off without a break. A link that flaps faster keeps FEC on.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "now/statement.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { kVencFecHoldS = 10 /* ARCHITECTURE §9 */ };

// The standard datagram for this bitrate: the 12 mode's above 8000 kbit/s,
// else the 8 mode's, which also holds before the first cap.
static inline int venc_payload(uint32_t bitrate_kbps) { return bitrate_kbps > NOW_CAP_8_KBPS ? 2200 : 1400; }

typedef struct {
  uint32_t bitrate_kbps;  // wanted video0.bitrate; 0: venc's own is left alone
  int fec;                // wanted outgoing.fec: 1 on, 0 off, -1 venc's own is left alone
  uint64_t up_since_us;   // when the link came up; 0 while it is down
  uint64_t fec_hold_us;   // how long the link is up before FEC goes off
} venc_rule;

// `fec_auto`: FEC follows the link; it starts on, since a camera boots blind.
static inline void venc_rule_init(venc_rule* r, int fec_auto, unsigned fec_hold_s) {
  r->bitrate_kbps = 0;
  r->fec = fec_auto ? 1 : -1;
  r->up_since_us = 0;
  r->fec_hold_us = (uint64_t)fec_hold_s * 1000000u;
}

// A statement received at now_us. 1 when a wanted value changed.
static inline int venc_rule_statement(venc_rule* r, int up, uint32_t cap_kbps, uint64_t now_us) {
  const uint32_t bitrate = r->bitrate_kbps;
  const int fec = r->fec;
  if (cap_kbps == NOW_CAP_8_KBPS || cap_kbps == NOW_CAP_12_KBPS) r->bitrate_kbps = cap_kbps;  // any other is not now_link's
  if (!up) r->up_since_us = 0;
  else if (!r->up_since_us) r->up_since_us = now_us ? now_us : 1;
  if (fec >= 0) r->fec = !up || (fec && (now_us < r->up_since_us || now_us - r->up_since_us < r->fec_hold_us));
  return r->bitrate_kbps != bitrate || r->fec != fec;
}

#ifdef __cplusplus
}
#endif
