// SPDX-License-Identifier: GPL-2.0-or-later
// The link report (docs/WIRE.md §12): the camera's now_link sends its
// per-second judgement to 127.0.0.1:14654 for wbn_rc's OSD. Local only, never
// on the air. Plain C, so now_link (C++) and wbn_rc (C) share one codec.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { NOW_REPORT_LEN = 7, NOW_REPORT_PORT = 14654 };

typedef struct {
  int8_t rssi_dbm;   // mean over the second of the frames heard from the peer; 0: none heard
  uint8_t channel;   // the home channel
  uint16_t reasons;  // HealthReason bits (include/now/health.h); 0: good
} now_report;

static inline void now_report_encode(const now_report* r, uint8_t* out) {
  out[0] = 0x57;
  out[1] = 0x52;
  out[2] = 1;
  out[3] = (uint8_t)r->rssi_dbm;
  out[4] = r->channel;
  out[5] = (uint8_t)r->reasons;
  out[6] = (uint8_t)(r->reasons >> 8);
}

// 1 and *r filled for a version 1 report (a longer one's tail is ignored), else 0.
static inline int now_report_decode(const uint8_t* p, size_t n, now_report* r) {
  if (n < NOW_REPORT_LEN || p[0] != 0x57 || p[1] != 0x52 || p[2] != 1) return 0;
  r->rssi_dbm = (int8_t)p[3];
  r->channel = p[4];
  r->reasons = (uint16_t)(p[5] | p[6] << 8);
  return 1;
}

#ifdef __cplusplus
}
#endif
