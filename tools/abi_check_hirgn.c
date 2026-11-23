// SPDX-License-Identifier: GPL-2.0-or-later
// Compile-only check that src/osd/hirgn_abi.h matches the HiSilicon CV610 SDK:
//   arm-openipc-linux-musleabi-gcc -fsyntax-only \
//     -I<opensdk>/kernel/include/hi3516cv6xx -Isrc/osd tools/abi_check_hirgn.c
// Every assert compares a local type with the SDK's, so a wrong field,
// padding or enum value fails the build. The SDK headers are not in this repo.
#include <stddef.h>

#include "hirgn_abi.h"
#include "ot_common_region.h"

#define SAME(a, b) _Static_assert(sizeof(a) == sizeof(b), #a " size")
#define AT(a, fa, b, fb) _Static_assert(offsetof(a, fa) == offsetof(b, fb), #a "." #fa " offset")

SAME(hirgn_size, ot_size);
SAME(hirgn_attr, ot_rgn_attr);
AT(hirgn_attr, fmt, ot_rgn_attr, attr.overlay.pixel_format);
AT(hirgn_attr, bg_color, ot_rgn_attr, attr.overlay.bg_color);
AT(hirgn_attr, size, ot_rgn_attr, attr.overlay.size);
AT(hirgn_attr, canvas_num, ot_rgn_attr, attr.overlay.canvas_num);
SAME(hirgn_chn, ot_mpp_chn);
AT(hirgn_chn, chn, ot_mpp_chn, chn_id);
SAME(hirgn_chn_attr, ot_rgn_chn_attr);
AT(hirgn_chn_attr, type, ot_rgn_chn_attr, type);
AT(hirgn_chn_attr, u, ot_rgn_chn_attr, attr);
AT(hirgn_chn_attr, u.overlay.x, ot_rgn_chn_attr, attr.overlay_chn.point.x);
AT(hirgn_chn_attr, u.overlay.fg_alpha, ot_rgn_chn_attr, attr.overlay_chn.fg_alpha);
AT(hirgn_chn_attr, u.overlay.layer, ot_rgn_chn_attr, attr.overlay_chn.layer);
AT(hirgn_chn_attr, u.overlay.qp_enable, ot_rgn_chn_attr, attr.overlay_chn.qp_info.enable);
AT(hirgn_chn_attr, u.overlay.qp_val, ot_rgn_chn_attr, attr.overlay_chn.qp_info.qp_val);
AT(hirgn_chn_attr, u.overlay.dst, ot_rgn_chn_attr, attr.overlay_chn.dst);
SAME(hirgn_canvas, ot_rgn_canvas_info);
AT(hirgn_canvas, size, ot_rgn_canvas_info, size);
AT(hirgn_canvas, stride, ot_rgn_canvas_info, stride);
AT(hirgn_canvas, fmt, ot_rgn_canvas_info, pixel_format);
AT(hirgn_canvas, virt, ot_rgn_canvas_info, virt_addr);
_Static_assert(sizeof(ot_rgn_handle) == 4 && sizeof(td_bool) == 4, "handle, bool");
_Static_assert(HIRGN_OVERLAY == OT_RGN_OVERLAY && HIRGN_ARGB4444 == OT_PIXEL_FORMAT_ARGB_4444 &&
                   HIRGN_ID_VENC == OT_ID_VENC && HIRGN_JPEG_MAIN == OT_RGN_ATTACH_JPEG_MAIN,
               "enum values");
