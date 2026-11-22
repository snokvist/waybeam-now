// SPDX-License-Identifier: GPL-2.0-or-later
// Compile-only check that src/osd/mirgn_abi.h matches the SigmaStar SDK:
//   arm-openipc-linux-gnueabihf-gcc -fsyntax-only -I<sdk include> \
//     -Isrc/osd tools/abi_check_mirgn.c
// Every assert compares a local type with the SDK's, so a wrong field,
// padding or enum value fails the build. Needs the SDK headers (waybeam-hub
// vendor/sigmastar/include), which this repo does not carry.
#include <stddef.h>

#include "mi_rgn.h"
#include "mirgn_abi.h"

#define SAME(a, b) _Static_assert(sizeof(a) == sizeof(b), #a " size")
#define AT(a, fa, b, fb) _Static_assert(offsetof(a, fa) == offsetof(b, fb), #a "." #fa " offset")

SAME(rgn_size, MI_RGN_Size_t);
SAME(rgn_attr, MI_RGN_Attr_t);
AT(rgn_attr, fmt, MI_RGN_Attr_t, stOsdInitParam.ePixelFmt);
AT(rgn_attr, size, MI_RGN_Attr_t, stOsdInitParam.stSize);
SAME(rgn_chnport, MI_RGN_ChnPort_t);
AT(rgn_chnport, port, MI_RGN_ChnPort_t, s32OutputPortId);
SAME(rgn_alpha, MI_RGN_OsdAlphaAttr_t);
SAME(rgn_invert, MI_RGN_OsdInvertColorAttr_t);
SAME(rgn_osd_port, MI_RGN_OsdChnPortParam_t);
AT(rgn_osd_port, alpha, MI_RGN_OsdChnPortParam_t, stOsdAlphaAttr);
AT(rgn_osd_port, invert, MI_RGN_OsdChnPortParam_t, stColorInvertAttr);
SAME(rgn_port_param, MI_RGN_ChnPortParam_t);
AT(rgn_port_param, x, MI_RGN_ChnPortParam_t, stPoint.u32X);
AT(rgn_port_param, y, MI_RGN_ChnPortParam_t, stPoint.u32Y);
AT(rgn_port_param, u, MI_RGN_ChnPortParam_t, unPara);
SAME(rgn_canvas, MI_RGN_CanvasInfo_t);
AT(rgn_canvas, virt, MI_RGN_CanvasInfo_t, virtAddr);
AT(rgn_canvas, size, MI_RGN_CanvasInfo_t, stSize);
AT(rgn_canvas, stride, MI_RGN_CanvasInfo_t, u32Stride);
SAME(rgn_palette, MI_RGN_PaletteTable_t);
_Static_assert(sizeof(MI_RGN_HANDLE) == 4, "handle");
_Static_assert(RGN_TYPE_OSD == E_MI_RGN_TYPE_OSD && RGN_FMT_ARGB4444 == E_MI_RGN_PIXEL_FORMAT_ARGB4444 &&
                   RGN_MOD_VPE == E_MI_RGN_MODID_VPE && RGN_PIXEL_ALPHA == E_MI_RGN_PIXEL_ALPHA,
               "enum values");
