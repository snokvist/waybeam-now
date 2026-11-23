// SPDX-License-Identifier: GPL-2.0-or-later
// The few HiSilicon CV610 (Hi3516CV6xx) region types osd_backend_hirgn.c
// passes to libss_mpi.so, declared locally so the repo carries no SDK
// headers. Field for field from the SDK's ot_common_region.h, ot_common.h and
// ot_common_video.h (32-bit physical addresses, as the CV610 builds use);
// td_bool and enums are 4 bytes. tools/abi_check_hirgn.c asserts every size,
// offset and value against the real headers on the musl toolchain.
#pragma once
#include <stdint.h>

enum {
  HIRGN_OVERLAY = 0,     // OT_RGN_OVERLAY
  HIRGN_ARGB4444 = 9,    // OT_PIXEL_FORMAT_ARGB_4444
  HIRGN_ID_VENC = 8,     // OT_ID_VENC
  HIRGN_JPEG_MAIN = 0,   // OT_RGN_ATTACH_JPEG_MAIN
};

typedef struct {
  uint32_t w, h;  // ot_size
} hirgn_size;

typedef struct {        // ot_rgn_attr, type OT_RGN_OVERLAY
  int32_t type;
  int32_t fmt;          // attr.overlay.pixel_format
  uint32_t bg_color;
  hirgn_size size;
  uint32_t canvas_num;
  uint32_t clut[16];
} hirgn_attr;

typedef struct {  // ot_mpp_chn
  int32_t mod, dev, chn;
} hirgn_chn;

typedef struct {        // ot_rgn_chn_attr, type OT_RGN_OVERLAY
  int32_t show;         // td_bool is_show
  int32_t type;
  union {               // ot_rgn_type_chn_attr
    struct {            // ot_rgn_overlay_chn_attr
      int32_t x, y;     // point
      uint32_t fg_alpha, bg_alpha, layer;
      int32_t qp_enable, qp_abs, qp_val;  // qp_info
      int32_t dst;      // ot_rgn_attach_dst
    } overlay;
    uint32_t whole[14];  // the union's size, set by its largest member
  } u;
} hirgn_chn_attr;

typedef struct {  // ot_rgn_canvas_info
  uint32_t phys;
  hirgn_size size;
  uint32_t stride;
  int32_t fmt;
  void* virt;
} hirgn_canvas;
