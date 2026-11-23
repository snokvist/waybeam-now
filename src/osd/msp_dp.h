// SPDX-License-Identifier: GPL-2.0-or-later
// MSP DisplayPort: an MSPv1 stream parser and the character grid it draws.
// From waybeam-hub 69f98d6 src/mod_msp.c (relicensed GPL-2.0-or-later by its
// author for waybeam-now), trimmed to the DisplayPort path: no telemetry
// value store, no lock (one thread), and a grid of configured size.
// Spec: coordination protocols/msp-displayport.md.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
  MSP_DISPLAYPORT = 182,
  MSP_SET_OSD_CANVAS = 188,
  DP_HEARTBEAT = 0,
  DP_CLEAR_SCREEN = 2,
  DP_WRITE_STRING = 3,
  DP_DRAW_SCREEN = 4,
  DP_ATTR_PAGE = 0x03,  // font page
  DP_ATTR_BLINK = 0x40,
  DP_BLANK = 0x20,      // the transparent glyph
  DP_COLS_MAX = 60,     // INAV's largest fixed grid is 60x22
  DP_ROWS_MAX = 22,
  DP_COLS_DEFAULT = 53,  // Betaflight HD: wbn_osd's default --grid, and wbn_rc's own screen
  DP_ROWS_DEFAULT = 20,
  MSP_DP_UDP_PORT = 14653,  // MSP DisplayPort as UDP (coordination port-registry)
};

typedef struct {
  uint8_t glyph, attr;
} dp_cell;

typedef struct {
  int cols, rows;
  dp_cell back[DP_ROWS_MAX][DP_COLS_MAX];   // CLEAR and WRITE land here
  dp_cell front[DP_ROWS_MAX][DP_COLS_MAX];  // what DRAW committed: render this
  uint32_t generation;                       // +1 per DRAW
  uint64_t frames, bad, draws, writes, clears, heartbeats;
  uint64_t dropped;  // a WRITE outside the grid (row, col) or with no text
  uint64_t clipped;  // characters past the right edge
  uint8_t f[5 + 255 + 1];  // '$' 'M' dir size cmd payload checksum
  size_t len;
} msp_dp;

// cols x rows, each at most DP_*_MAX. Both buffers blank.
void msp_dp_init(msp_dp* d, int cols, int rows);
// Any chunking of the byte stream. Only FC-to-host ('>') DisplayPort
// frames change the grid; everything else is counted and ignored.
void msp_dp_feed(msp_dp* d, const uint8_t* p, size_t n);
// An MSPv1 frame into out (n + 6 bytes): dir '<' a request to the FC, '>'
// what an FC sends (wbn_rc's own DisplayPort). Returns its length.
size_t msp_frame(uint8_t* out, uint8_t dir, uint8_t cmd, const uint8_t* payload, uint8_t n);

#ifdef __cplusplus
}
#endif
