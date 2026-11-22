// SPDX-License-Identifier: GPL-2.0-or-later
// The CV610 (Hi3516CV6xx) overlay: one ss_mpi region, ARGB4444, attached to
// the encoder's channel (VENC 0/0). From waybeam-hub 69f98d6
// src/osd_backend_hirgn.c (relicensed GPL-2.0-or-later by its author),
// without LVGL and with the SDK loaded at run time (hirgn_abi.h).
//
// Kept from the hub, each for a measured reason:
// - Never ss_mpi_sys_init / _exit: venc owns the media system, and an exit
//   here would take its state with it. Attaching from another process works
//   without an init (hub #201).
// - Handle 8 on layer 1: venc's debug OSD uses handle 0 / layer 0.
// - The canvas is double-buffered (canvas_num 2): UpdateCanvas flips which
//   buffer GetCanvasInfo hands out, so the buffer written now was last shown
//   two commits ago. A commit copies its own rects and the previous commit's.
// - Both buffers cleared at create: the SDK recycles them unzeroed.
// - 50 ms between detach and destroy, as venc's debug OSD settles.
// - A venc restart deletes every region (its sys_exit wipes the table): the
//   commits then fail and wbn_osd rebuilds the overlay after 1-2 s.
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "hirgn_abi.h"
#include "osd_backend.h"

const char* const osd_backend_name = "hirgn";

enum { HANDLE = 8, LAYER = 1 };

static struct {
  int32_t (*create)(uint32_t, const hirgn_attr*);
  int32_t (*destroy)(uint32_t);
  int32_t (*attach)(uint32_t, const hirgn_chn*, const hirgn_chn_attr*);
  int32_t (*detach)(uint32_t, const hirgn_chn*);
  int32_t (*canvas)(uint32_t, hirgn_canvas*);
  int32_t (*update)(uint32_t);
} g_sdk;

static const hirgn_chn g_chn = {HIRGN_ID_VENC, 0, 0};
static int g_w, g_h, g_created, g_attached;
// The previous commit's rects: the other buffer still lacks them.
static osd_rect g_prev[OSD_RECTS_MAX];
static int g_prev_n;

// libss_mpi needs these loaded first, RTLD_GLOBAL (step 0, on the lean image).
static int load(void) {
  if (g_sdk.update) return 0;  // the last symbol: set only by a complete load
  static const char* const libs[] = {"libsecurec.so", "libot_osal.so", "libss_mpi_sysmem.so",
                                     "libss_mpi_sysbind.so", "libss_mpi.so"};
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
  SYM(create, "ss_mpi_rgn_create")
  SYM(destroy, "ss_mpi_rgn_destroy")
  SYM(attach, "ss_mpi_rgn_attach_to_chn")
  SYM(detach, "ss_mpi_rgn_detach_from_chn")
  SYM(canvas, "ss_mpi_rgn_get_canvas_info")
  SYM(update, "ss_mpi_rgn_update_canvas")
#undef SYM
  printf("{\"ev\":\"abi\",\"attr\":%zu,\"chn_attr\":%zu,\"canvas\":%zu}\n", sizeof(hirgn_attr),
         sizeof(hirgn_chn_attr), sizeof(hirgn_canvas));
  return 0;
}

static int canvas_ok(const hirgn_canvas* c) {
  return c->virt && c->size.w >= (uint32_t)g_w && c->size.h >= (uint32_t)g_h && c->stride >= (uint32_t)g_w * 2u;
}

// Both buffers zeroed and shown, one GetCanvasInfo per UpdateCanvas.
static int clear_both(void) {
  for (int k = 0; k < 2; k++) {
    hirgn_canvas c;
    memset(&c, 0, sizeof c);
    if (g_sdk.canvas(HANDLE, &c) || !canvas_ok(&c)) return -1;
    for (uint32_t y = 0; y < c.size.h; y++) memset((uint8_t*)c.virt + (size_t)y * c.stride, 0, c.stride);
    if (g_sdk.update(HANDLE)) return -1;
  }
  return 0;
}

int osd_backend_open(const osd_layout* l, int vw, int vh) {
  (void)vw;
  (void)vh;
  osd_backend_close();
  if (load()) return -1;
  g_w = l->w;
  g_h = l->h;
  // Our handle left by a run that did not exit cleanly: take it back.
  if (!g_sdk.detach(HANDLE, &g_chn)) usleep(50000);
  g_sdk.destroy(HANDLE);

  hirgn_attr a;
  memset(&a, 0, sizeof a);
  a.type = HIRGN_OVERLAY;
  a.fmt = HIRGN_ARGB4444;
  a.size = (hirgn_size){(uint32_t)l->w, (uint32_t)l->h};  // even: osd_layout_calc
  a.canvas_num = 2;
  int32_t r = g_sdk.create(HANDLE, &a);
  if (r) {
    fprintf(stderr, "wbn_osd: ss_mpi_rgn_create %dx%d: 0x%x\n", l->w, l->h, (unsigned)r);
    osd_backend_close();
    return -1;
  }
  g_created = 1;
  hirgn_chn_attr p;
  memset(&p, 0, sizeof p);
  p.show = 1;
  p.type = HIRGN_OVERLAY;
  p.u.overlay.x = l->x;
  p.u.overlay.y = l->y;
  p.u.overlay.fg_alpha = 255;  // ARGB4444 carries its own alpha per pixel
  p.u.overlay.layer = LAYER;
  p.u.overlay.dst = HIRGN_JPEG_MAIN;  // 0; only a JPEG channel reads it
  if ((r = g_sdk.attach(HANDLE, &g_chn, &p))) {  // venc not up: its channel does not exist
    fprintf(stderr, "wbn_osd: ss_mpi_rgn_attach_to_chn VENC 0/0 at %d,%d: 0x%x\n", l->x, l->y, (unsigned)r);
    osd_backend_close();
    return -1;
  }
  g_attached = 1;
  if (clear_both()) {
    fprintf(stderr, "wbn_osd: ss_mpi_rgn canvas unavailable after attach\n");
    osd_backend_close();
    return -1;
  }
  g_prev_n = 0;
  return 0;
}

static void copy(const hirgn_canvas* c, const uint16_t* buf, int stride, const osd_rect* r, int n) {
  for (int i = 0; i < n; i++)
    for (int y = r[i].y; y < r[i].y + r[i].h; y++)
      memcpy((uint8_t*)c->virt + (size_t)y * c->stride + (size_t)r[i].x * 2u,
             buf + (size_t)y * (size_t)stride + (size_t)r[i].x, (size_t)r[i].w * 2u);
}

int osd_backend_commit(const uint16_t* buf, int stride, const osd_rect* r, int n) {
  hirgn_canvas c;
  memset(&c, 0, sizeof c);
  if (!g_attached || g_sdk.canvas(HANDLE, &c) || !canvas_ok(&c)) return -1;
  copy(&c, buf, stride, g_prev, g_prev_n);
  copy(&c, buf, stride, r, n);
  if (g_sdk.update(HANDLE)) {
    // Whether it flipped is unknowable: the next commits send the whole window.
    g_prev[0] = (osd_rect){0, 0, g_w, g_h};
    g_prev_n = 1;
    return -1;
  }
  memcpy(g_prev, r, (size_t)n * sizeof *r);
  g_prev_n = n;
  return 0;
}

void osd_backend_close(void) {
  if (g_attached) {
    clear_both();
    g_sdk.detach(HANDLE, &g_chn);
    usleep(50000);  // the encoder drains its reference before the region is freed
  }
  if (g_created) g_sdk.destroy(HANDLE);
  g_attached = g_created = 0;
  g_w = g_h = g_prev_n = 0;
}
