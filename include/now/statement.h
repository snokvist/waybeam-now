// SPDX-License-Identifier: GPL-2.0-or-later
// The capacity statement's reader (docs/WIRE.md §9), plain C: wire.h and the
// camera's venc adaptor, wbn_venc, share it.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { NOW_STATEMENT_LEN_V1 = 16, NOW_STATEMENT_LEN = 17 };
// The modes' caps (D39, D44): a statement's capacity_kbps.
enum { NOW_CAP_8_KBPS = 8000, NOW_CAP_12_KBPS = 12000, NOW_CAP_4_KBPS = 4000 };
// D46: the auto mode's index (link.h kModes) and its rungs, lowest first: the
// video MCS, the cap a statement carries on that rung, and venc's datagram
// size at venc's default 25 % FEC parity (12 video packets a frame at
// 50 fps; wbn_venc works the size out from venc's actual parity,
// venc_frame_payload in src/venc/venc_rule.h). Shared by the link and wbn_venc.
enum { NOW_MODE_AUTO = 3, NOW_MODE_AUTO60 = 4, NOW_MODE_UNKNOWN = 0xFF, NOW_RUNGS = 5 };
// D46 (2026-12-15): the two autos, AUTO 50 (mode 3) and AUTO 60 (mode 4),
// share the rungs and the rule, from the first (MCS1, 4000 kbit/s), where
// blind video goes too. Mode 4 was AUTO 100 at first, and started at the
// second while it cut a frame into 10 datagrams: the first rung's were
// under venc's smallest.
static inline int now_mode_auto(uint8_t mode) { return mode == NOW_MODE_AUTO || mode == NOW_MODE_AUTO60; }
// An auto mode's lowest rung, an index into now_rungs; 0 for any other mode.
static inline uint8_t now_auto_floor(uint8_t mode) { (void)mode; return 0; }
typedef struct {
  uint8_t mcs;
  uint32_t cap_kbps;
  uint16_t payload;
} now_rung;
static const now_rung now_rungs[NOW_RUNGS] = {
    {1, 4000, 833}, {2, 6000, 1250}, {3, 8000, 1667}, {4, 12000, 2500}, {5, 18000, 3750}};
// The abstract socket a camera's now_link always sends its statement to
// (ARCHITECTURE D40); nobody listening costs one datagram every 100 ms.
#define NOW_STATEMENT_SOCKET "@now-stmt"
// now_link's state directory (src/state.h); wbn_venc keeps venc's sensor mode there (D44).
#define NOW_STATE_DIR "/etc/waybeam-now/state"

typedef struct {
  uint8_t link_up;
  uint32_t capacity_kbps, queue_ms, expired;
  uint8_t mode;  // the camera's mode (link.h kModes); NOW_MODE_UNKNOWN from a version 1 statement
} now_statement;

static inline uint32_t now_statement_le32(const uint8_t* p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

// 1 and *s filled for a version 2 statement, or a version 1 one (an older
// now_link: no mode), else 0.
static inline int now_statement_decode(const uint8_t* p, size_t n, now_statement* s) {
  const int v1 = n == NOW_STATEMENT_LEN_V1 && p[2] == 1, v2 = n == NOW_STATEMENT_LEN && p[2] == 2;
  if (!(v1 || v2) || p[0] != 0x57 || p[1] != 0x4E || p[3] > 1) return 0;
  s->link_up = p[3];
  s->mode = v2 ? p[16] : (uint8_t)NOW_MODE_UNKNOWN;
  s->capacity_kbps = now_statement_le32(p + 4);
  s->queue_ms = now_statement_le32(p + 8);
  s->expired = now_statement_le32(p + 12);
  return 1;
}

#ifdef __cplusplus
}
#endif
