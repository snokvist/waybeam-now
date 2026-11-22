// SPDX-License-Identifier: GPL-2.0-or-later
// The MSP grid as pixels: where the grid sits on the video (layout), the
// glyph atlas at the cell size (font), and the per-cell diff that writes
// changed cells into an ARGB4444 overlay buffer (canvas). No I/O, no SDK.
// The blit and diff from waybeam-hub 69f98d6 src/hud/hud_msp_canvas.c
// (relicensed GPL-2.0-or-later by its author), without LVGL.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "msp_dp.h"

#ifdef __cplusplus
extern "C" {
#endif

// The grid on a vw x vh video: cells of 2k x 3k (the fonts' 2:3 glyph),
// k = min(vw / (2 cols), vh / (3 rows), max_k), the window centred. Width,
// height, x and y are always even (CV610 regions are 2-aligned and must not be
// truncated under the blitter). 0, or -1 when k would be below 2.
typedef struct {
  int k, cell_w, cell_h;
  int x, y, w, h;  // the window on the video
} osd_layout;
int osd_layout_calc(int vw, int vh, int cols, int rows, int max_k, osd_layout* out);

// Glyph atlas, ARGB4444 (A4 R4 G4 B4, high to low), already at the cell size:
// 256 glyphs stacked vertically per page, pages side by side.
typedef struct {
  uint16_t* px;
  int glyph_w, glyph_h, pages;
} osd_font;
// From an RGBA8 sheet (msposd layout: glyph height = h / 256, width 2/3 of
// it). A sheet whose glyph differs from cell_w x cell_h is box-resampled to
// it once here (area-weighted, up or down), so the blit is always 1:1. 0, or
// -1 (bad geometry, no memory).
int osd_font_from_rgba(osd_font* f, const uint8_t* rgba, int w, int h, int cell_w, int cell_h);
void osd_font_free(osd_font* f);

// A dirty rectangle in window pixels.
typedef struct {
  int x, y, w, h;
} osd_rect;

// What is on the overlay per cell, to redraw only what changed.
typedef struct {
  dp_cell drawn[DP_ROWS_MAX][DP_COLS_MAX];  // glyph + page; DP_BLANK when clear
  uint32_t gen;
  int blink;  // -1: nothing drawn yet
} osd_canvas;
void osd_canvas_reset(osd_canvas* c);  // the next update redraws every cell
// Draws d's committed grid into buf (the window, ARGB4444, stride in pixels):
// changed cells only, a cell with attr DP_ATTR_BLINK blanked in the second
// half of each second. One rect per row with a change (at most d->rows).
// Returns the rect count; 0 when neither the grid nor the blink phase moved.
int osd_canvas_update(osd_canvas* c, const msp_dp* d, const osd_font* f, const osd_layout* l, uint64_t now_ms,
                      uint16_t* buf, int stride, osd_rect* rects);

#ifdef __cplusplus
}
#endif
