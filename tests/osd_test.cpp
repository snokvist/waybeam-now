// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_osd's core without an overlay: the MSP DisplayPort parser, the grid
// layout, the glyph atlas and the per-cell blit (src/osd/).
#include <cstring>
#include <string>
#include <vector>

#include "check.h"
#include "../src/osd/msp_dp.h"
#include "../src/osd/osd_render.h"

using Bytes = std::vector<uint8_t>;

// An FC-to-host MSPv1 frame, as Betaflight sends it.
static Bytes msp(uint8_t cmd, const Bytes& payload, uint8_t dir = '>') {
  Bytes f{'$', 'M', dir, uint8_t(payload.size()), cmd};
  uint8_t x = uint8_t(payload.size()) ^ cmd;
  for (uint8_t b : payload) {
    f.push_back(b);
    x ^= b;
  }
  f.push_back(x);
  return f;
}
static Bytes write_str(uint8_t row, uint8_t col, const std::string& s, uint8_t attr = 0) {
  Bytes p{DP_WRITE_STRING, row, col, attr};
  p.insert(p.end(), s.begin(), s.end());
  return msp(MSP_DISPLAYPORT, p);
}
static Bytes dp(uint8_t sub) { return msp(MSP_DISPLAYPORT, {sub}); }
static void feed(msp_dp* d, const Bytes& b) { msp_dp_feed(d, b.data(), b.size()); }

// A font sheet in the msposd layout: glyph g on page p is a solid colour
// (r = g, g = 16 * p, b = 0xAA, opaque); glyph 0x20 is fully transparent.
static Bytes sheet(int gw, int gh, int pages) {
  const int w = gw * pages, h = gh * 256;
  Bytes s(size_t(w) * size_t(h) * 4, 0);
  for (int p = 0; p < pages; p++)
    for (int g = 0; g < 256; g++) {
      if (g == DP_BLANK) continue;
      for (int y = 0; y < gh; y++)
        for (int x = 0; x < gw; x++) {
          uint8_t* px = &s[(size_t(g * gh + y) * size_t(w) + size_t(p * gw + x)) * 4];
          px[0] = uint8_t(g);
          px[1] = uint8_t(16 * p);
          px[2] = 0xAA;
          px[3] = 0xFF;
        }
    }
  return s;
}
// Atlas pixel (x, y) of glyph g on page p.
static uint16_t at(const osd_font& f, int p, int g, int x, int y) {
  return osd_font_glyph(&f, p, g)[size_t(y) * size_t(f.glyph_w) + size_t(x)];
}
static uint16_t solid(int g, int p) {  // sheet()'s colour after ARGB4444 rounding
  auto q = [](unsigned v) { return (v * 15 + 127) / 255; };
  return uint16_t(0xF000 | q(unsigned(g)) << 8 | q(16u * unsigned(p)) << 4 | q(0xAA));
}

int main() {
  // Layout: the 16:9 targets, the 1080p fallback, and evenness everywhere.
  {
    osd_layout l;
    CHECK(osd_layout_calc(1280, 720, 53, 20, 0, &l) == 0);
    CHECK(l.k == 12 && l.cell_w == 24 && l.cell_h == 36 && l.w == 1272 && l.h == 720 && l.x == 4 && l.y == 0);
    CHECK(osd_layout_calc(1920, 1080, 53, 20, 0, &l) == 0);
    CHECK(l.k == 18 && l.cell_w == 36 && l.cell_h == 54 && l.w == 1908 && l.h == 1080 && l.x == 6 && l.y == 0);
    CHECK(osd_layout_calc(1920, 1080, 53, 20, 12, &l) == 0);
    CHECK(l.k == 12 && l.w == 1272 && l.h == 720 && l.x == 324 && l.y == 180);
    CHECK(osd_layout_calc(200, 100, 53, 20, 0, &l) == -1);  // k would be 1
    int odd = 0;
    for (int vw = 320; vw <= 1920; vw += 2)
      for (int vh = 240; vh <= 1080; vh += 6)
        for (int rows = 13; rows <= DP_ROWS_MAX; rows += 3)
          for (int cols = 30; cols <= DP_COLS_MAX; cols += 7) {
            if (osd_layout_calc(vw, vh, cols, rows, 0, &l)) continue;
            odd += (l.w | l.h | l.x | l.y) & 1;
            odd += l.x + l.w > vw || l.y + l.h > vh || l.cell_w * 3 != l.cell_h * 2;
          }
    CHECK(odd == 0);
  }

  // Parser: a stream in odd chunks; WRITE lands in back, DRAW commits it.
  {
    msp_dp d;
    msp_dp_init(&d, 53, 20);
    Bytes s{0x00, '$', 'x'};  // noise and a false start
    for (const Bytes& f : {dp(DP_CLEAR_SCREEN), write_str(3, 50, "ABCDE", 0x41), dp(DP_HEARTBEAT)})
      s.insert(s.end(), f.begin(), f.end());
    for (size_t i = 0; i < s.size(); i += 5) msp_dp_feed(&d, s.data() + i, std::min<size_t>(5, s.size() - i));
    CHECK(d.frames == 3 && d.bad == 0 && d.writes == 1 && d.clipped == 2 && d.heartbeats == 1);
    CHECK(d.generation == 0 && d.front[3][50].glyph == DP_BLANK);  // not drawn yet
    feed(&d, dp(DP_DRAW_SCREEN));
    CHECK(d.generation == 1 && d.front[3][50].glyph == 'A' && d.front[3][52].glyph == 'C');
    CHECK(d.front[3][50].attr == 0x41);

    // Out of the grid: counted, nothing written. A 40x20 grid drops col 45.
    msp_dp d2;
    msp_dp_init(&d2, 40, 20);
    feed(&d2, write_str(20, 0, "X"));
    feed(&d2, write_str(0, 45, "X"));
    feed(&d2, msp(MSP_DISPLAYPORT, {DP_WRITE_STRING, 1, 1, 0}));  // no text
    CHECK(d2.dropped == 3 && d2.writes == 0);

    // A bad checksum and our own request echoed ('<') change nothing.
    Bytes bad = write_str(0, 0, "Z");
    bad.back() ^= 1;
    feed(&d2, bad);
    const uint8_t canvas[2] = {53, 20};
    uint8_t req[8];
    CHECK(msp_frame(req, '<', MSP_SET_OSD_CANVAS, canvas, 2) == 8);
    msp_dp_feed(&d2, req, 8);
    CHECK(d2.bad == 1 && d2.frames == 4 && d2.writes == 0);
  }

  // Atlas: 1:1 copy and colour order, and a box-filtered 1.5x scale.
  {
    const Bytes s = sheet(24, 36, 2);
    osd_font f;
    CHECK(osd_font_from_rgba(&f, s.data(), 48, 36 * 256, 24, 36) == 0);
    CHECK(f.pages == 2 && f.glyph_w == 24 && f.glyph_h == 36);
    CHECK(at(f, 0, 'A', 0, 0) == solid('A', 0));
    CHECK(at(f, 1, 'A', 23, 35) == solid('A', 1));
    CHECK(at(f, 0, DP_BLANK, 5, 10) == 0);
    osd_font_free(&f);

    osd_font g;
    CHECK(osd_font_from_rgba(&g, s.data(), 48, 36 * 256, 36, 54) == 0);
    int wrong = 0;
    for (int y = 0; y < 54; y++)
      for (int x = 0; x < 36; x++) {
        wrong += at(g, 0, '7', x, y) != solid('7', 0);  // solid stays solid
        wrong += at(g, 1, DP_BLANK, x, y) != 0;         // clear stays clear
      }
    CHECK(wrong == 0);
    osd_font_free(&g);
    CHECK(osd_font_from_rgba(&g, s.data(), 48, 100, 24, 36) == -1);  // not 256 glyphs tall

    // Upscaling 1.5x keeps every stroke the same weight: glyph c holds a
    // 1-px white vertical line at column c. Area resampling spreads each
    // over 1.5 px (alpha 15 + 7 = 22 per row, the half pixel being 127 of
    // 255, whichever way it straddles); nearest-neighbour would make it 1 or
    // 2 px (15 or 30).
    Bytes lines(size_t(24) * 36 * 256 * 4, 0);
    for (int c = 0; c < 24; c++)
      for (int y = 0; y < 36; y++) {
        uint8_t* px = &lines[(size_t(c * 36 + y) * 24 + size_t(c)) * 4];
        px[0] = px[1] = px[2] = px[3] = 0xFF;
      }
    osd_font u;
    CHECK(osd_font_from_rgba(&u, lines.data(), 24, 36 * 256, 36, 54) == 0);
    int uneven = 0;
    for (int c = 0; c < 24; c++) {
      int sum = 0;
      for (int x = 0; x < 36; x++) sum += at(u, 0, c, x, 20) >> 12;
      uneven += sum != 22;
    }
    CHECK(uneven == 0);
    osd_font_free(&u);
  }

  // Canvas: a clear buffer draws only what is not blank, then only what
  // changed; spans split at gaps; blink; bad page.
  {
    const Bytes s = sheet(24, 36, 2);
    osd_font f;
    osd_font_from_rgba(&f, s.data(), 48, 36 * 256, 24, 36);
    osd_layout l;
    osd_layout_calc(1280, 720, 53, 20, 0, &l);
    std::vector<uint16_t> buf(size_t(l.w) * size_t(l.h), 0);
    msp_dp d;
    msp_dp_init(&d, 53, 20);
    osd_canvas c;
    osd_canvas_reset(&c);
    osd_rect r[OSD_RECTS_MAX];

    CHECK(osd_canvas_update(&c, &d, &f, &l, 0, buf.data(), l.w, r) == 0);    // a blank grid on a clear buffer
    CHECK(osd_canvas_update(&c, &d, &f, &l, 100, buf.data(), l.w, r) == 0);  // nothing moved

    // One cell on page 1, in colour: one rect, the glyph at its place.
    feed(&d, write_str(5, 10, "Q", 0x01));
    feed(&d, dp(DP_DRAW_SCREEN));
    CHECK(osd_canvas_update(&c, &d, &f, &l, 200, buf.data(), l.w, r) == 1);
    CHECK(r[0].x == 240 && r[0].y == 180 && r[0].w == 24 && r[0].h == 36);
    CHECK(buf[size_t(180) * 1272 + 240] == solid('Q', 1) && buf[size_t(215) * 1272 + 263] == solid('Q', 1));
    CHECK(buf[size_t(180) * 1272 + 239] == 0 && buf[size_t(180) * 1272 + 264] == 0);

    // The same screen redrawn: a new generation, no changed cell, no rect.
    feed(&d, write_str(5, 10, "Q", 0x01));
    feed(&d, dp(DP_DRAW_SCREEN));
    CHECK(osd_canvas_update(&c, &d, &f, &l, 300, buf.data(), l.w, r) == 0);

    // Spans: cells 3 apart share one rect; 4 or more unchanged cells split it.
    feed(&d, write_str(9, 2, "x"));
    feed(&d, write_str(9, 6, "y"));
    feed(&d, write_str(9, 50, "z"));
    feed(&d, dp(DP_DRAW_SCREEN));
    CHECK(osd_canvas_update(&c, &d, &f, &l, 300, buf.data(), l.w, r) == 2);
    CHECK(r[0].x == 48 && r[0].w == 5 * 24 && r[1].x == 50 * 24 && r[1].w == 24 && r[1].y == 9 * 36);

    // Blink: off in the second half-second, back on after.
    feed(&d, write_str(7, 2, "B", DP_ATTR_BLINK));
    feed(&d, write_str(7, 9, "C"));
    feed(&d, dp(DP_DRAW_SCREEN));
    CHECK(osd_canvas_update(&c, &d, &f, &l, 400, buf.data(), l.w, r) == 2 && r[0].x == 48 && r[1].x == 9 * 24);
    CHECK(osd_canvas_update(&c, &d, &f, &l, 600, buf.data(), l.w, r) == 1 && r[0].x == 48 && r[0].w == 24);
    CHECK(buf[size_t(7 * 36) * 1272 + 48] == 0);
    CHECK(osd_canvas_update(&c, &d, &f, &l, 1000, buf.data(), l.w, r) == 1);
    CHECK(buf[size_t(7 * 36) * 1272 + 48] == solid('B', 0));

    // A page past the font's falls back to page 0.
    feed(&d, write_str(0, 0, "P", 0x03));
    feed(&d, dp(DP_DRAW_SCREEN));
    CHECK(osd_canvas_update(&c, &d, &f, &l, 1100, buf.data(), l.w, r) == 1);
    CHECK(buf[0] == solid('P', 0));
    osd_font_free(&f);
  }
  return check_done("osd");
}
