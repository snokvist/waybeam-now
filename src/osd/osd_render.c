// SPDX-License-Identifier: GPL-2.0-or-later
// Layout, font atlas and per-cell blit (osd_render.h).
#include "osd_render.h"

#include <stdlib.h>
#include <string.h>

enum { BLINK_MS = 500 };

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

int osd_font_from_rgba(osd_font* f, const uint8_t* rgba, int w, int h, int cell_w, int cell_h) {
  memset(f, 0, sizeof *f);
  if (h <= 0 || h % 256 || cell_w < 1 || cell_h < 1) return -1;
  const int gh = h / 256, gw = gh * 2 / 3;
  if (gw < 1 || w < gw) return -1;
  const int pages = w / gw;
  const int aw = pages * cell_w, ah = 256 * cell_h;
  f->px = (uint16_t*)malloc((size_t)aw * (size_t)ah * sizeof *f->px);
  if (!f->px) return -1;
  f->glyph_w = cell_w;
  f->glyph_h = cell_h;
  f->pages = pages;
  // Each atlas pixel is the area-weighted average of the source pixels its
  // footprint overlaps (exact box resampling, up or down; 1:1 when the sizes
  // match), in premultiplied alpha so transparent neighbours do not darken
  // edges. Coordinates are in 1/cell units, so every weight is an integer.
  // Footprints stay inside their glyph: no glyph bleeds into the next.
  for (int p = 0; p < pages; p++)
    for (int g = 0; g < 256; g++)
      for (int y = 0; y < cell_h; y++) {
        const int fy0 = y * gh, fy1 = fy0 + gh;  // footprint, in 1/cell_h of a source row
        for (int x = 0; x < cell_w; x++) {
          const int fx0 = x * gw, fx1 = fx0 + gw;
          uint64_t r = 0, gg = 0, b = 0, a = 0, area = 0;
          for (int sy = fy0 / cell_h; sy * cell_h < fy1; sy++) {
            const int oy = (fy1 < (sy + 1) * cell_h ? fy1 : (sy + 1) * cell_h) - (fy0 > sy * cell_h ? fy0 : sy * cell_h);
            for (int sx = fx0 / cell_w; sx * cell_w < fx1; sx++) {
              const int ox = (fx1 < (sx + 1) * cell_w ? fx1 : (sx + 1) * cell_w) - (fx0 > sx * cell_w ? fx0 : sx * cell_w);
              const uint64_t wgt = (uint64_t)ox * (uint64_t)oy;
              const uint8_t* s = rgba + ((size_t)(g * gh + sy) * (size_t)w + (size_t)(p * gw + sx)) * 4;
              r += wgt * s[0] * s[3];
              gg += wgt * s[1] * s[3];
              b += wgt * s[2] * s[3];
              a += wgt * s[3];
              area += wgt;
            }
          }
          uint16_t v = 0;
          if (a) v = argb4444((unsigned)(r / a), (unsigned)(gg / a), (unsigned)(b / a), (unsigned)(a / area));
          f->px[(size_t)(g * cell_h + y) * (size_t)aw + (size_t)(p * cell_w + x)] = v;
        }
      }
  return 0;
}

void osd_font_free(osd_font* f) {
  free(f->px);
  f->px = NULL;
}

void osd_canvas_reset(osd_canvas* c) {
  memset(c, 0, sizeof *c);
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
  const size_t aw = (size_t)f->pages * (size_t)f->glyph_w;
  const uint16_t* src = f->px + (size_t)glyph * (size_t)f->glyph_h * aw + (size_t)page * (size_t)f->glyph_w;
  for (int y = 0; y < l->cell_h; y++) memcpy(dst + (size_t)y * (size_t)stride, src + (size_t)y * aw, bytes);
}

int osd_canvas_update(osd_canvas* c, const msp_dp* d, const osd_font* f, const osd_layout* l, uint64_t now_ms,
                      uint16_t* buf, int stride, osd_rect* rects) {
  const int blink = (int)((now_ms / BLINK_MS) & 1);
  if (c->blink >= 0 && c->gen == d->generation && c->blink == blink) return 0;
  int n = 0;
  for (int r = 0; r < d->rows; r++) {
    int lo = -1, hi = -1;
    for (int col = 0; col < d->cols; col++) {
      const dp_cell* s = &d->front[r][col];
      uint8_t glyph = s->glyph, page = s->attr & DP_ATTR_PAGE;
      if ((s->attr & DP_ATTR_BLINK) && blink) glyph = DP_BLANK;
      if (page >= f->pages) page = 0;
      if (glyph == DP_BLANK) page = 0;
      dp_cell* was = &c->drawn[r][col];
      if (c->blink >= 0 && was->glyph == glyph && was->attr == page) continue;
      blit(f, l, r, col, glyph, page, buf, stride);
      *was = (dp_cell){glyph, page};
      if (lo < 0) lo = col;
      hi = col;
    }
    if (lo >= 0) rects[n++] = (osd_rect){lo * l->cell_w, r * l->cell_h, (hi - lo + 1) * l->cell_w, l->cell_h};
  }
  c->gen = d->generation;
  c->blink = blink;
  return n;
}
