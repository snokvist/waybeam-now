// SPDX-License-Identifier: GPL-2.0-or-later
// MSP DisplayPort parser and grid (msp_dp.h).
#include "msp_dp.h"

#include <string.h>

static void blank(dp_cell g[DP_ROWS_MAX][DP_COLS_MAX]) {
  for (int r = 0; r < DP_ROWS_MAX; r++)
    for (int c = 0; c < DP_COLS_MAX; c++) g[r][c] = (dp_cell){DP_BLANK, 0};
}

void msp_dp_init(msp_dp* d, int cols, int rows) {
  memset(d, 0, sizeof *d);
  d->cols = cols < 1 ? 1 : cols > DP_COLS_MAX ? DP_COLS_MAX : cols;
  d->rows = rows < 1 ? 1 : rows > DP_ROWS_MAX ? DP_ROWS_MAX : rows;
  blank(d->back);
  blank(d->front);
}

static void displayport(msp_dp* d, const uint8_t* p, size_t n) {
  if (!n) return;
  switch (p[0]) {
    case DP_HEARTBEAT:
      d->heartbeats++;
      break;
    case DP_CLEAR_SCREEN:
      blank(d->back);
      d->clears++;
      break;
    case DP_WRITE_STRING: {  // sub, row, col, attr, chars...
      if (n < 5 || p[1] >= d->rows || p[2] >= d->cols) {
        d->dropped++;
        break;
      }
      const int row = p[1], col = p[2];
      size_t k = n - 4;
      if (k > (size_t)(d->cols - col)) {
        d->clipped += k - (size_t)(d->cols - col);
        k = (size_t)(d->cols - col);
      }
      for (size_t i = 0; i < k; i++) d->back[row][col + (int)i] = (dp_cell){p[4 + i], p[3]};
      d->writes++;
      break;
    }
    case DP_DRAW_SCREEN:
      memcpy(d->front, d->back, sizeof d->front);
      d->generation++;
      d->draws++;
      break;
    default:  // RELEASE, OPTIONS, SYS: nothing to draw
      break;
  }
}

void msp_dp_feed(msp_dp* d, const uint8_t* p, size_t n) {
  for (size_t i = 0; i < n; i++) {
    const uint8_t b = p[i];
    // The preamble: '$' 'M' then a direction; anything else restarts the hunt.
    if (d->len == 0 && b != '$') continue;
    if ((d->len == 1 && b != 'M') || (d->len == 2 && b != '>' && b != '<')) {
      d->len = b == '$';
      if (d->len) d->f[0] = b;
      continue;
    }
    d->f[d->len++] = b;
    if (d->len < 5) continue;
    const size_t size = d->f[3];
    if (d->len < size + 6) continue;
    uint8_t x = 0;
    for (size_t j = 3; j < size + 5; j++) x ^= d->f[j];
    if (x != d->f[size + 5]) {
      d->bad++;
    } else {
      d->frames++;
      if (d->f[2] == '>' && d->f[4] == MSP_DISPLAYPORT) displayport(d, d->f + 5, size);
    }
    d->len = 0;
  }
}

size_t msp_frame(uint8_t* out, uint8_t dir, uint8_t cmd, const uint8_t* payload, uint8_t n) {
  out[0] = '$';
  out[1] = 'M';
  out[2] = dir;
  out[3] = n;
  out[4] = cmd;
  uint8_t x = n ^ cmd;
  for (uint8_t i = 0; i < n; i++) x ^= out[5 + i] = payload[i];
  out[5 + n] = x;
  return (size_t)n + 6;
}
