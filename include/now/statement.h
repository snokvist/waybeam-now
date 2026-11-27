// SPDX-License-Identifier: GPL-2.0-or-later
// The capacity statement's reader (docs/WIRE.md §9), plain C: wire.h and the
// camera's venc adaptor, wbn_venc, share it.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The caps a statement says while the link is up: the throughput modes'
// (ARCHITECTURE D39; link.h kModes).
enum { NOW_STATEMENT_LEN = 16, NOW_CAP_8M_KBPS = 8000, NOW_CAP_12M_KBPS = 12000 };
// The abstract socket a camera's now_link always sends its statement to
// (ARCHITECTURE D40); nobody listening costs one datagram every 100 ms.
#define NOW_STATEMENT_SOCKET "@now-stmt"

typedef struct {
  uint8_t link_up;
  uint32_t capacity_kbps, queue_ms, expired;
} now_statement;

static inline uint32_t now_statement_le32(const uint8_t* p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

// 1 and *s filled for a version 1 statement, else 0.
static inline int now_statement_decode(const uint8_t* p, size_t n, now_statement* s) {
  if (n != NOW_STATEMENT_LEN || p[0] != 0x57 || p[1] != 0x4E || p[2] != 1 || p[3] > 1) return 0;
  s->link_up = p[3];
  s->capacity_kbps = now_statement_le32(p + 4);
  s->queue_ms = now_statement_le32(p + 8);
  s->expired = now_statement_le32(p + 12);
  return 1;
}

#ifdef __cplusplus
}
#endif
