// SPDX-License-Identifier: GPL-2.0-or-later
// The host's overlay: each commit writes the whole video frame as a PPM
// (grey checks for the video, the overlay blended on top) to $WBN_OSD_PPM
// (default wbn_osd.ppm), replaced atomically. For looking at, and for the
// end-to-end test.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osd_backend.h"

const char* const osd_backend_name = "file";

static osd_layout g_l;
static int g_vw, g_vh;
static uint16_t* g_buf;
static uint8_t* g_rgb;

int osd_backend_open(const osd_layout* l, int vw, int vh, uint16_t** buf, int* stride) {
  osd_backend_close();
  g_buf = (uint16_t*)calloc((size_t)l->w * (size_t)l->h, sizeof *g_buf);
  g_rgb = (uint8_t*)malloc((size_t)vw * (size_t)vh * 3);
  if (!g_buf || !g_rgb) {
    osd_backend_close();
    return -1;
  }
  g_l = *l;
  g_vw = vw;
  g_vh = vh;
  *buf = g_buf;
  *stride = l->w;
  return 0;
}

int osd_backend_commit(const osd_rect* r, int n) {
  (void)r;
  (void)n;
  if (!g_buf) return -1;
  for (int y = 0; y < g_vh; y++)
    for (int x = 0; x < g_vw; x++) {
      unsigned v = ((x >> 4) + (y >> 4)) & 1 ? 0x60 : 0x50;  // the "video"
      unsigned c[3] = {v, v, v};
      const int wx = x - g_l.x, wy = y - g_l.y;
      if (wx >= 0 && wy >= 0 && wx < g_l.w && wy < g_l.h) {
        const uint16_t p = g_buf[(size_t)wy * (size_t)g_l.w + (size_t)wx];
        const unsigned a = (p >> 12) * 17;
        for (int i = 0; i < 3; i++) c[i] = (((p >> (8 - 4 * i)) & 15) * 17 * a + c[i] * (255 - a)) / 255;
      }
      uint8_t* o = g_rgb + ((size_t)y * (size_t)g_vw + (size_t)x) * 3;
      o[0] = (uint8_t)c[0];
      o[1] = (uint8_t)c[1];
      o[2] = (uint8_t)c[2];
    }
  const char* path = getenv("WBN_OSD_PPM");
  if (!path || !*path) path = "wbn_osd.ppm";
  char tmp[4096];
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE* f = fopen(tmp, "wb");
  if (!f) return -1;
  fprintf(f, "P6\n%d %d\n255\n", g_vw, g_vh);
  const int ok = fwrite(g_rgb, 1, (size_t)g_vw * (size_t)g_vh * 3, f) == (size_t)g_vw * (size_t)g_vh * 3;
  if (fclose(f) || !ok) return -1;
  return rename(tmp, path) ? -1 : 0;
}

void osd_backend_close(void) {
  free(g_buf);
  free(g_rgb);
  g_buf = NULL;
  g_rgb = NULL;
}
