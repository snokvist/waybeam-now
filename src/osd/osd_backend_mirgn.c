// SPDX-License-Identifier: GPL-2.0-or-later
// The Star6E (SSC338Q) overlay: one MI_RGN OSD region, ARGB4444, on VPE
// channel 0 port 0, the encoder's input. From waybeam-hub 69f98d6
// src/osd_backend_mirgn.c and src/rgn_backend_star6e.c (relicensed
// GPL-2.0-or-later by their author), without LVGL and with the SDK loaded
// at run time (no SDK headers or libraries in this repo; mirgn_abi.h).
//
// Kept from the hub, each for a measured reason:
// - Drawing goes to a shadow; a commit copies the dirty rects into the live
//   canvas in one short pass. The canvas is composited onto every frame as it
//   is written, so drawing in place ships half-drawn glyphs.
// - The canvas is cleared at create: the SDK recycles canvas memory without
//   zeroing it, and only changed cells are drawn.
// - 100 ms between detach and destroy: VPE may still read the region, and
//   freeing it under VPE faults the MMU.
// - MI_RGN_Init ... DeInit around it, the hub's path beside venc.
// Changed: handle 8, not 0 (venc's debug OSD uses 0 on the same port when
// debug.showOsd is on; running both is unsupported until tested).
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "mirgn_abi.h"
#include "osd_backend.h"

const char* const osd_backend_name = "mirgn";

enum { HANDLE = 8 };

static struct {
  int loaded;
  int32_t (*init)(rgn_palette*);
  int32_t (*deinit)(void);
  int32_t (*create)(uint32_t, rgn_attr*);
  int32_t (*destroy)(uint32_t);
  int32_t (*attach)(uint32_t, rgn_chnport*, rgn_port_param*);
  int32_t (*detach)(uint32_t, rgn_chnport*);
  int32_t (*canvas)(uint32_t, rgn_canvas*);
  int32_t (*update)(uint32_t);
} g_sdk;

static rgn_chnport g_port = {RGN_MOD_VPE, 0, 0, 0};
static uint16_t* g_shadow;
static int g_w, g_h, g_inited, g_created, g_attached;

// libmi_rgn needs libmi_sys's symbols, and libmi_sys the OS wrapper's: load
// them first with RTLD_GLOBAL (step 0, measured on the lean image).
static int load(void) {
  if (g_sdk.loaded) return 0;
  static const char* const libs[] = {"libcam_os_wrapper.so", "libmi_sys.so", "libmi_rgn.so"};
  void* h = NULL;
  for (unsigned i = 0; i < sizeof libs / sizeof *libs; i++)
    if (!(h = dlopen(libs[i], RTLD_NOW | RTLD_GLOBAL))) {
      fprintf(stderr, "wbn_osd: %s\n", dlerror());
      return -1;
    }
#define SYM(f, name)                                        \
  if (!(*(void**)&g_sdk.f = dlsym(h, name))) {              \
    fprintf(stderr, "wbn_osd: %s: %s\n", name, dlerror()); \
    return -1;                                              \
  }
  SYM(init, "MI_RGN_Init")
  SYM(deinit, "MI_RGN_DeInit")
  SYM(create, "MI_RGN_Create")
  SYM(destroy, "MI_RGN_Destroy")
  SYM(attach, "MI_RGN_AttachToChn")
  SYM(detach, "MI_RGN_DetachFromChn")
  SYM(canvas, "MI_RGN_GetCanvasInfo")
  SYM(update, "MI_RGN_UpdateCanvas")
#undef SYM
  g_sdk.loaded = 1;
  return 0;
}

// One GetCanvasInfo per UpdateCanvas, as the hub pairs them: the caller
// fetched c.
static void clear_canvas(const rgn_canvas* c) {
  for (uint32_t y = 0; y < c->size.h; y++) memset((uint8_t*)(uintptr_t)c->virt + (size_t)y * c->stride, 0, c->stride);
  g_sdk.update(HANDLE);
}

// The canvas the window fits in: checked on every fetch, since the SDK may
// hand back another buffer; a changed one fails the commit (and the overlay
// is rebuilt) instead of being written past.
static int canvas_ok(const rgn_canvas* c, int w, int h) {
  return c->virt && c->size.w >= (uint32_t)w && c->size.h >= (uint32_t)h && c->stride >= (uint32_t)w * 2u;
}

int osd_backend_open(const osd_layout* l, int vw, int vh, uint16_t** buf, int* stride) {
  (void)vw;
  (void)vh;
  osd_backend_close();
  if (load()) return -1;
  printf("{\"ev\":\"abi\",\"attr\":%zu,\"port_param\":%zu,\"canvas\":%zu,\"palette\":%zu}\n", sizeof(rgn_attr),
         sizeof(rgn_port_param), sizeof(rgn_canvas), sizeof(rgn_palette));
  static rgn_palette pal;  // unused by ARGB4444, required by the call
  int32_t r = g_sdk.init(&pal);
  if (r) {
    fprintf(stderr, "wbn_osd: MI_RGN_Init: %d\n", r);
    return -1;
  }
  g_inited = 1;
  // Our handle left by a run that did not exit cleanly: take it back, with
  // the same settle as close (freeing a region VPE still reads faults the
  // MMU). Nothing to detach: both calls just fail.
  if (!g_sdk.detach(HANDLE, &g_port)) usleep(100000);
  g_sdk.destroy(HANDLE);

  rgn_attr a = {RGN_TYPE_OSD, RGN_FMT_ARGB4444, {(uint32_t)l->w, (uint32_t)l->h}};
  if ((r = g_sdk.create(HANDLE, &a))) {
    fprintf(stderr, "wbn_osd: MI_RGN_Create %dx%d: %d\n", l->w, l->h, r);
    osd_backend_close();
    return -1;
  }
  g_created = 1;
  rgn_port_param p;
  memset(&p, 0, sizeof p);
  p.show = 1;
  p.x = (uint32_t)l->x;
  p.y = (uint32_t)l->y;
  p.u.osd.layer = 0;
  p.u.osd.alpha.mode = RGN_PIXEL_ALPHA;
  if ((r = g_sdk.attach(HANDLE, &g_port, &p))) {
    fprintf(stderr, "wbn_osd: MI_RGN_AttachToChn VPE 0/0 at %d,%d: %d\n", l->x, l->y, r);
    osd_backend_close();
    return -1;
  }
  g_attached = 1;
  rgn_canvas c;
  if ((r = g_sdk.canvas(HANDLE, &c)) || !canvas_ok(&c, l->w, l->h)) {
    fprintf(stderr, "wbn_osd: MI_RGN_GetCanvasInfo: %d, canvas %ux%u stride %u for %dx%d\n", r, c.size.w,
            c.size.h, c.stride, l->w, l->h);
    osd_backend_close();
    return -1;
  }
  clear_canvas(&c);
  g_shadow = (uint16_t*)calloc((size_t)l->w * (size_t)l->h, sizeof *g_shadow);
  if (!g_shadow) {
    osd_backend_close();
    return -1;
  }
  g_w = l->w;
  g_h = l->h;
  *buf = g_shadow;
  *stride = l->w;
  return 0;
}

int osd_backend_commit(const osd_rect* r, int n) {
  rgn_canvas c;
  if (!g_shadow || g_sdk.canvas(HANDLE, &c) || !canvas_ok(&c, g_w, g_h)) return -1;
  for (int i = 0; i < n; i++)
    for (int y = r[i].y; y < r[i].y + r[i].h; y++)
      memcpy((uint8_t*)(uintptr_t)c.virt + (size_t)y * c.stride + (size_t)r[i].x * 2u,
             g_shadow + (size_t)y * (size_t)g_w + (size_t)r[i].x, (size_t)r[i].w * 2u);
  return g_sdk.update(HANDLE) ? -1 : 0;
}

void osd_backend_close(void) {
  rgn_canvas c;
  if (g_attached) {
    if (!g_sdk.canvas(HANDLE, &c) && c.virt) clear_canvas(&c);
    g_sdk.detach(HANDLE, &g_port);
    usleep(100000);  // VPE drains its reference before the region is freed
  }
  if (g_created) g_sdk.destroy(HANDLE);
  if (g_inited) g_sdk.deinit();
  g_attached = g_created = g_inited = 0;
  free(g_shadow);
  g_shadow = NULL;
  g_w = g_h = 0;
}
