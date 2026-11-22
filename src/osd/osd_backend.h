// SPDX-License-Identifier: GPL-2.0-or-later
// The overlay wbn_osd draws into. Exactly one implementation is linked per
// build: osd_backend_file.c (host: a PPM picture), osd_backend_mirgn.c
// (Star6E MI_RGN) or osd_backend_hirgn.c (CV610 ss_mpi region). wbn_osd draws into its own window buffer; a commit copies
// rects of it into the overlay in one short pass (the overlay is shown as it
// is written, so drawing in it directly would show half-drawn glyphs).
#pragma once
#include <stdint.h>

#include "osd_render.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const char* const osd_backend_name;
// The overlay for window l on a vw x vh video, cleared. 0 or -1.
int osd_backend_open(const osd_layout* l, int vw, int vh);
// Shows rects r of buf (the window, ARGB4444, stride in pixels). 0 or -1.
int osd_backend_commit(const uint16_t* buf, int stride, const osd_rect* r, int n);
// Clears and removes the overlay. Safe to call when not open.
void osd_backend_close(void);

#ifdef __cplusplus
}
#endif
