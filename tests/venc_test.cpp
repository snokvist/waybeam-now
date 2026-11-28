// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_venc's rule (src/venc/venc_rule.h, ARCHITECTURE D40): the bitrate
// follows the stated cap and survives a link that is down, and FEC follows
// the link with its hold-off.
#include "check.h"
#include "venc_rule.h"

int main() {
  const uint64_t s = 1000000;
  // The bitrate: nothing wanted before the first cap, whatever a statement's
  // 0 says (the link is down: a camera boots blind); a cap is taken at once,
  // and kept while down.
  {
    venc_rule r;
    venc_rule_init(&r, 0, kVencFecHoldS);
    CHECK(r.bitrate_kbps == 0 && r.fec == -1);
    CHECK(!venc_rule_statement(&r, 0, 0, 1 * s) && r.bitrate_kbps == 0);
    CHECK(venc_rule_statement(&r, 1, 12000, 2 * s) && r.bitrate_kbps == 12000);
    CHECK(venc_rule_statement(&r, 1, 8000, 3 * s) && r.bitrate_kbps == 8000);
    CHECK(!venc_rule_statement(&r, 0, 0, 4 * s) && r.bitrate_kbps == 8000);
    CHECK(venc_rule_statement(&r, 1, 12000, 5 * s) && r.bitrate_kbps == 12000);
    // The payload: each mode's standard datagram, the 8 mode's before any cap.
    CHECK(venc_payload(0) == 1400 && venc_payload(8000) == 1400 && venc_payload(12000) == 2200 && venc_payload(4000) == 900);
    // Only the modes' caps are taken: anything else on the socket is not now_link's.
    CHECK(!venc_rule_statement(&r, 1, 4000000, 6 * s) && !venc_rule_statement(&r, 1, 9000, 7 * s) && r.bitrate_kbps == 12000);
    CHECK(r.fec == -1);  // not asked to follow the link: never touched, up for any time
    CHECK(!venc_rule_statement(&r, 1, 12000, 60 * s) && r.fec == -1);
  }
  // FEC following the link: on at start (a camera boots blind) and while
  // down; off once the link has been up 10 s without a break; on again the
  // moment it goes down.
  {
    venc_rule r;
    venc_rule_init(&r, 1, kVencFecHoldS);
    CHECK(r.fec == 1);
    CHECK(!venc_rule_statement(&r, 0, 0, 1 * s) && r.fec == 1);
    CHECK(venc_rule_statement(&r, 1, 8000, 2 * s) && r.fec == 1);  // up: the first cap, and the hold-off starts
    CHECK(!venc_rule_statement(&r, 1, 8000, 11 * s) && r.fec == 1);
    CHECK(venc_rule_statement(&r, 1, 8000, 12 * s) && r.fec == 0);  // 10 s up
    CHECK(!venc_rule_statement(&r, 1, 8000, 100 * s) && r.fec == 0);
    CHECK(venc_rule_statement(&r, 0, 0, 101 * s) && r.fec == 1);  // down: on at once
    // Flapping faster than the hold-off: FEC stays on, with no change to write.
    int changes = 0;
    for (uint64_t t = 102; t < 200; t++) changes += venc_rule_statement(&r, t % 8 != 0, 8000, t * s);
    CHECK(changes == 0 && r.fec == 1);
    for (uint64_t t = 200; t < 203; t++) changes += venc_rule_statement(&r, 1, 8000, t * s);
    CHECK(changes == 0 && r.fec == 1);  // the last break was t = 192: up since 193, 9 s at 202
    for (uint64_t t = 203; t < 215; t++) changes += venc_rule_statement(&r, 1, 8000, t * s);
    CHECK(changes == 1 && r.fec == 0);
    // A mode change while up does not restart the hold-off.
    CHECK(venc_rule_statement(&r, 1, 12000, 215 * s) && r.fec == 0 && r.bitrate_kbps == 12000);
  }
  // A clock that reads 0 when the link comes up does not skip the hold-off.
  {
    venc_rule r;
    venc_rule_init(&r, 1, kVencFecHoldS);
    CHECK(venc_rule_statement(&r, 1, 8000, 0) && r.fec == 1);
    CHECK(!venc_rule_statement(&r, 1, 8000, 9 * s) && r.fec == 1);
    CHECK(venc_rule_statement(&r, 1, 8000, 11 * s) && r.fec == 0);
  }
  // D44, the range mode: its cap is taken while the link is down too (a
  // camera switched or booted into it blind), FEC stays on however long the
  // link is up, and leaving it puts FEC back on the hold-off.
  {
    venc_rule r;
    venc_rule_init(&r, 1, kVencFecHoldS);
    CHECK(venc_rule_statement(&r, 0, 4000, 1 * s) && r.bitrate_kbps == 4000 && r.fec == 1 && venc_rule_range(&r));
    CHECK(!venc_rule_statement(&r, 1, 4000, 2 * s) && !venc_rule_statement(&r, 1, 4000, 100 * s) && r.fec == 1);
    CHECK(venc_rule_statement(&r, 1, 8000, 101 * s) && r.fec == 0 && r.bitrate_kbps == 8000);  // up 99 s: off at once
    // Not following the link: FEC left alone in the range mode too.
    venc_rule_init(&r, 0, kVencFecHoldS);
    CHECK(venc_rule_statement(&r, 1, 4000, 1 * s) && r.fec == -1);
  }
  // D44, the frame rate: 50 in the range mode; outside it the mode for
  // venc's saved fps while a restore is pending (at start, and from leaving
  // the range mode), else nothing.
  {
    venc_rule r;
    venc_rule_init(&r, 1, kVencFecHoldS);
    CHECK(r.restore == 1 && venc_rule_fps(&r, 94) == 94);
    r.restore = 0;  // what wbn_venc does once the mode is pinned or has nothing to pin
    CHECK(venc_rule_statement(&r, 1, 8000, 1 * s) && venc_rule_fps(&r, 94) == 0);
    CHECK(venc_rule_statement(&r, 1, 12000, 2 * s) && r.restore == 0);  // 8 to 12: no restore
    CHECK(venc_rule_statement(&r, 1, 4000, 3 * s) && venc_rule_fps(&r, 94) == kVencRangeFps);
    CHECK(venc_rule_statement(&r, 1, 8000, 4 * s) && r.restore == 1 && venc_rule_fps(&r, 94) == 94);
    // Still pending until wbn_venc clears it (a refused pin, a venc that does not answer).
    CHECK(!venc_rule_statement(&r, 1, 8000, 5 * s) && r.restore == 1);
  }
  // venc_pick_mode against venc 0.94.0's IMX662 table: 50 is mode 6 from the
  // 94 mode, and back; a rate the running mode holds keeps it; an older
  // table, another capture size or an unlisted running mode: -1.
  {
    const venc_mode imx662[] = {{0, 1920, 1080, 30, 30},   {1, 1920, 1080, 60, 60},  {2, 1920, 1080, 90, 90},
                                {3, 1920, 1080, 100, 100}, {4, 1920, 1080, 95, 95}, {5, 1920, 1080, 94, 94},
                                {6, 1920, 1080, 50, 50}};
    CHECK(venc_pick_mode(imx662, 7, 5, 50) == 6 && venc_pick_mode(imx662, 7, 6, 94) == 5);
    CHECK(venc_pick_mode(imx662, 7, 6, 100) == 3 && venc_pick_mode(imx662, 7, 6, 60) == 1 && venc_pick_mode(imx662, 7, 6, 50) == 6);
    CHECK(venc_pick_mode(imx662, 6, 5, 50) == -1);   // venc 0.93.0: no 50
    CHECK(venc_pick_mode(imx662, 7, 9, 50) == -1);   // running mode not listed
    CHECK(venc_pick_mode(imx662, 7, 5, 120) == -1);  // no mode for the rate
    const venc_mode imx335[] = {{0, 2592, 1944, 30, 30}, {1, 2560, 1440, 45, 45}};
    CHECK(venc_pick_mode(imx335, 2, 0, 50) == -1);
    const venc_mode imx415[] = {{0, 3840, 2160, 1, 30}, {1, 1920, 1080, 1, 90}};  // Star6E: a range holds 50
    CHECK(venc_pick_mode(imx415, 2, 1, 50) == 1);
  }
  return check_done("venc");
}
