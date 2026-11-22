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

// Glyph atlas, ARGB4444 (A4 R4 G4 B4, high to low), already at the cell size,
// one glyph after another (page 0's 256, then page 1's ...): a glyph's rows
// are contiguous, glyph_w pixels each.
typedef struct {
  uint16_t* px;
  int glyph_w, glyph_h, pages;
} osd_font;
const uint16_t* osd_font_glyph(const osd_font* f, int page, int glyph);
// From an RGBA8 sheet (msposd layout: glyph height = h / 256, width 2/3 of
// it). A sheet whose glyph differs from cell_w x cell_h is box-resampled to
// it once here (area-weighted, up or down), so the blit is always 1:1. 0, or
// -1 (bad geometry, no memory).
int osd_font_from_rgba(osd_font* f, const uint8_t* rgba, int w, int h, int cell_w, int cell_h);
void osd_font_free(osd_font* f);  // and zeroes it

// A dirty rectangle in window pixels. A run needs a cell and 4 gap cells.
enum { OSD_RECTS_MAX = DP_ROWS_MAX * ((DP_COLS_MAX + 4) / 5) };
typedef struct {
  int x, y, w, h;
} osd_rect;

// What is on the overlay per cell, to redraw only what changed.
typedef struct {
  dp_cell drawn[DP_ROWS_MAX][DP_COLS_MAX];  // glyph + page; DP_BLANK when clear
  uint32_t gen;
  int blink;  // -1: nothing drawn yet
} osd_canvas;
// For a buffer that is all clear (as a fresh one is): every cell counts as
// blank, and the next update draws whatever is not.
void osd_canvas_reset(osd_canvas* c);
// Draws d's committed grid into buf (the window, ARGB4444, stride in pixels):
// changed cells only, a cell with attr DP_ATTR_BLINK blanked in the second
// half of each second. One rect per run of changed cells in a row, runs
// closer than 4 unchanged cells merged (at most OSD_RECTS_MAX). Returns the
// rect count; 0 when nothing changed.
int osd_canvas_update(osd_canvas* c, const msp_dp* d, const osd_font* f, const osd_layout* l, uint64_t now_ms,
                      uint16_t* buf, int stride, osd_rect* rects);

#ifdef __cplusplus
}
#endif
