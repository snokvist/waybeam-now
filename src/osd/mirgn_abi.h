// SPDX-License-Identifier: GPL-2.0-or-later
// The few SigmaStar Star6E MI_RGN types osd_backend_mirgn.c passes to
// libmi_rgn.so, declared locally so the repo carries no SDK headers (the
// approach waybeam_venc's sdk/ssc338q/hal/star/i6_rgn.h takes). Field for
// field from the SDK's mi_rgn_datatype.h / mi_common_datatype.h; MI_BOOL is
// one byte. tools/abi_check_mirgn.c asserts every size and offset against the real
// headers: build it with -DSDK_INC=<dir of mi_rgn.h> on the ARM toolchain.
#pragma once
#include <stdint.h>

enum {
  RGN_TYPE_OSD = 0,
  RGN_FMT_ARGB4444 = 1,
  RGN_MOD_VPE = 0,
  RGN_PIXEL_ALPHA = 0,
};

typedef struct {
  uint32_t w, h;  // MI_RGN_Size_t
} rgn_size;

typedef struct {  // MI_RGN_Attr_t
  int32_t type;   // MI_RGN_Type_e
  int32_t fmt;    // stOsdInitParam.ePixelFmt
  rgn_size size;  // stOsdInitParam.stSize
} rgn_attr;

typedef struct {  // MI_RGN_ChnPort_t
  int32_t mod, dev, chn, port;
} rgn_chnport;

// Nested exactly as the SDK nests them: each sub-struct is padded to its own
// alignment, which a flattened copy would get wrong.
typedef struct {     // MI_RGN_OsdAlphaAttr_t
  int32_t mode;      // MI_RGN_AlphaMode_e
  union {            // MI_RGN_AlphaModePara_u
    uint8_t bg_fg[2];  // stArgb1555Alpha
    uint8_t constant;  // u8ConstantAlpha
  } para;
} rgn_alpha;

typedef struct {     // MI_RGN_OsdInvertColorAttr_t
  uint8_t enable;    // MI_BOOL
  int32_t mode;      // MI_RGN_InvertColorMode_e
  uint16_t luma, wdiv, hdiv;
} rgn_invert;

typedef struct {  // MI_RGN_OsdChnPortParam_t
  uint32_t layer;
  rgn_alpha alpha;
  rgn_invert invert;
} rgn_osd_port;

typedef struct {  // MI_RGN_ChnPortParam_t
  uint8_t show;   // MI_BOOL
  uint32_t x, y;  // stPoint
  union {
    rgn_osd_port osd;
    uint32_t cover[4];  // MI_RGN_CoverChnPortParam_t: layer, size, colour
  } u;
} rgn_port_param;

typedef struct {     // MI_RGN_CanvasInfo_t
  uint64_t phy;      // MI_PHY
  unsigned long virt;  // MI_VIRT
  rgn_size size;
  uint32_t stride;
  int32_t fmt;
} rgn_canvas;

typedef struct {  // MI_RGN_PaletteTable_t
  uint8_t argb[256][4];
} rgn_palette;
