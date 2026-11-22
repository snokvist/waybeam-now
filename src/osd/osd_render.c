// SPDX-License-Identifier: GPL-2.0-or-later
// Layout, font atlas and per-cell blit (osd_render.h).
#include "osd_render.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum {
  BLINK_MS = 500,
  SPAN_GAP = 4,  // this many unchanged cells in a row end a dirty span
};

int osd_layout_calc(int vw, int vh, int cols, int rows, int max_k, osd_layout* out) {
  if (cols < 1 || rows < 1) return -1;
  int k = vw / (2 * cols);
  if (vh / (3 * rows) < k) k = vh / (3 * rows);
  if (max_k > 0 && max_k < k) k = max_k;
  if ((3 * k * rows) & 1) k--;  // odd rows at odd k: one step down keeps the height even
  if (k < 2) return -1;
  out->k = k;
  out->cell_w = 2 * k;
  out->cell_h = 3 * k;
  out->w = out->cell_w * cols;
  out->h = out->cell_h * rows;
  out->x = ((vw - out->w) / 2) & ~1;
  out->y = ((vh - out->h) / 2) & ~1;
  return 0;
}

static uint16_t argb4444(unsigned r, unsigned g, unsigned b, unsigned a) {
  // Round to nearest 4-bit level.
  return (uint16_t)(((a * 15 + 127) / 255) << 12 | ((r * 15 + 127) / 255) << 8 | ((g * 15 + 127) / 255) << 4 |
                    ((b * 15 + 127) / 255));
}

const uint16_t* osd_font_glyph(const osd_font* f, int page, int glyph) {
  return f->px + ((size_t)page * 256u + (size_t)glyph) * (size_t)f->glyph_h * (size_t)f->glyph_w;
}

int osd_font_from_rgba(osd_font* f, const uint8_t* rgba, int w, int h, int cell_w, int cell_h) {
  memset(f, 0, sizeof *f);
  if (h <= 0 || h % 256 || cell_w < 1 || cell_h < 1) return -1;
  const int gh = h / 256, gw = gh * 2 / 3;
  // Footprint sums stay in 32 bits (r <= gw*gh * 255 * 255) up to this glyph area.
  if (gw < 1 || w < gw || gw * gh >= 66051) return -1;
  const int pages = w / gw;
  const uint64_t bytes = (uint64_t)pages * 256u * (uint64_t)cell_w * (uint64_t)cell_h * sizeof *f->px;
  if (bytes > SIZE_MAX) return -1;  // an absurd cell on a 32-bit target
  f->px = (uint16_t*)malloc((size_t)bytes);
  if (!f->px) return -1;
  f->glyph_w = cell_w;
  f->glyph_h = cell_h;
  f->pages = pages;
  uint16_t* out = f->px;  // glyph after glyph, page 0's 256 first
  // Each atlas pixel is the area-weighted average of the source pixels its
  // footprint overlaps (exact box resampling, up or down; 1:1 when the sizes
  // match), in premultiplied alpha so transparent neighbours do not darken
  // edges. Coordinates are in 1/cell units, so every weight is an integer.
  // Footprints stay inside their glyph: no glyph bleeds into the next.
  for (int p = 0; p < pages; p++)
    for (int g = 0; g < 256; g++)
      for (int y = 0; y < cell_h; y++) {
        const int fy0 = y * gh, fy1 = fy0 + gh;  // footprint, in 1/cell_h of a source row
        for (int x = 0; x < cell_w; x++, out++) {
          if (gw == cell_w && gh == cell_h) {  // 1:1, the common case
            const uint8_t* s = rgba + ((size_t)(g * gh + y) * (size_t)w + (size_t)(p * gw + x)) * 4;
            *out = s[3] ? argb4444(s[0], s[1], s[2], s[3]) : 0;
            continue;
          }
          const int fx0 = x * gw, fx1 = fx0 + gw;
          uint32_t r = 0, gg = 0, b = 0, a = 0;
          for (int sy = fy0 / cell_h; sy * cell_h < fy1; sy++) {
            const int oy = (fy1 < (sy + 1) * cell_h ? fy1 : (sy + 1) * cell_h) - (fy0 > sy * cell_h ? fy0 : sy * cell_h);
            for (int sx = fx0 / cell_w; sx * cell_w < fx1; sx++) {
              const int ox = (fx1 < (sx + 1) * cell_w ? fx1 : (sx + 1) * cell_w) - (fx0 > sx * cell_w ? fx0 : sx * cell_w);
              const uint32_t wgt = (uint32_t)(ox * oy);
              const uint8_t* s = rgba + ((size_t)(g * gh + sy) * (size_t)w + (size_t)(p * gw + sx)) * 4;
              r += wgt * s[0] * s[3];
              gg += wgt * s[1] * s[3];
              b += wgt * s[2] * s[3];
              a += wgt * s[3];
            }
          }
          // The footprint's area is gw * gh in these units.
          *out = a ? argb4444(r / a, gg / a, b / a, a / (uint32_t)(gw * gh)) : 0;
        }
      }
  return 0;
}

void osd_font_free(osd_font* f) {
  free(f->px);
  f->px = NULL;
  f->glyph_w = f->glyph_h = f->pages = 0;
}

void osd_canvas_reset(osd_canvas* c) {
  for (int r = 0; r < DP_ROWS_MAX; r++)
    for (int col = 0; col < DP_COLS_MAX; col++) c->drawn[r][col] = (dp_cell){DP_BLANK, 0};
  c->gen = 0;
  c->blink = -1;
}

static void blit(const osd_font* f, const osd_layout* l, int row, int col, uint8_t glyph, uint8_t page,
                 uint16_t* buf, int stride) {
  uint16_t* dst = buf + (size_t)(row * l->cell_h) * (size_t)stride + (size_t)(col * l->cell_w);
  const size_t bytes = (size_t)l->cell_w * sizeof *dst;
  if (glyph == DP_BLANK) {
    for (int y = 0; y < l->cell_h; y++) memset(dst + (size_t)y * (size_t)stride, 0, bytes);
    return;
  }
  const uint16_t* src = osd_font_glyph(f, page, glyph);
  for (int y = 0; y < l->cell_h; y++) memcpy(dst + (size_t)y * (size_t)stride, src + (size_t)y * (size_t)l->cell_w, bytes);
}

int osd_canvas_update(osd_canvas* c, const msp_dp* d, const osd_font* f, const osd_layout* l, uint64_t now_ms,
                      uint16_t* buf, int stride, osd_rect* rects) {
  const int blink = (int)((now_ms / BLINK_MS) & 1);
  if (c->blink >= 0 && c->gen == d->generation && c->blink == blink) return 0;
  int n = 0;
  for (int r = 0; r < d->rows; r++) {
    int lo = -1, hi = -1;
    for (int col = 0; col <= d->cols; col++) {
      int changed = 0;
      if (col < d->cols) {
        const dp_cell* s = &d->front[r][col];
        uint8_t glyph = s->glyph, page = s->attr & DP_ATTR_PAGE;
        if ((s->attr & DP_ATTR_BLINK) && blink) glyph = DP_BLANK;
        if (page >= f->pages) page = 0;
        if (glyph == DP_BLANK) page = 0;
        dp_cell* was = &c->drawn[r][col];
        if (was->glyph != glyph || was->attr != page) {
          blit(f, l, r, col, glyph, page, buf, stride);
          *was = (dp_cell){glyph, page};
          changed = 1;
        }
      }
      if (changed) {
        if (lo < 0) lo = col;
        hi = col;
      } else if (lo >= 0 && (col == d->cols || col - hi >= SPAN_GAP)) {  // the span ends
        rects[n++] = (osd_rect){lo * l->cell_w, r * l->cell_h, (hi - lo + 1) * l->cell_w, l->cell_h};
        lo = -1;
      }
    }
  }
  c->gen = d->generation;
  c->blink = blink;
  return n;
}
