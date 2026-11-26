// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_venc's rule (src/venc/venc_rule.h, ARCHITECTURE D40): its caps are the
// link's modes, the bitrate follows the stated cap and survives a link that
// is down, and FEC follows the link with its hold-off.
#include "check.h"
#include "now/link.h"
#include "venc_rule.h"

using namespace now;

int main() {
  // The caps the adaptor knows are the link's modes; a stored cap that is
  // not one reads as the first, as now_link reads it (state.cpp parse_cap).
  {
    CHECK(sizeof kVencCaps / sizeof kVencCaps[0] == kNumModes);
    for (uint8_t m = 0; m < kNumModes; m++) CHECK(kVencCaps[m] == kModes[m].cap_kbps && venc_cap(kVencCaps[m]) == kVencCaps[m]);
    CHECK(venc_cap(0) == 8000 && venc_cap(10000) == 8000);
  }
  const uint64_t s = 1000000;
  // The bitrate: the stored mode's cap at start; a statement's 0 (the link is
  // down) changes nothing; a cap is taken at once, and kept while down.
  {
    venc_rule r;
    venc_rule_init(&r, 12000, 0, kVencFecHoldS);
    CHECK(r.bitrate_kbps == 12000 && r.fec == -1);
    CHECK(!venc_rule_statement(&r, 0, 0, 1 * s) && r.bitrate_kbps == 12000);
    CHECK(!venc_rule_statement(&r, 1, 12000, 2 * s));
    CHECK(venc_rule_statement(&r, 1, 8000, 3 * s) && r.bitrate_kbps == 8000);
    CHECK(!venc_rule_statement(&r, 0, 0, 4 * s) && r.bitrate_kbps == 8000);
    CHECK(venc_rule_statement(&r, 1, 12000, 5 * s) && r.bitrate_kbps == 12000);
    CHECK(r.fec == -1);  // not asked to follow the link: never touched, up for any time
    CHECK(!venc_rule_statement(&r, 1, 12000, 60 * s) && r.fec == -1);
    // The payload ceiling: raised for a mode above 8 Mbit/s only.
    CHECK(venc_payload_min(8000) == 0 && venc_payload_min(12000) == kVencBigPayload);
  }
  // FEC following the link: on at start (a camera boots blind) and while
  // down; off once the link has been up 10 s without a break; on again the
  // moment it goes down.
  {
    venc_rule r;
    venc_rule_init(&r, 8000, 1, kVencFecHoldS);
    CHECK(r.fec == 1);
    CHECK(!venc_rule_statement(&r, 0, 0, 1 * s) && r.fec == 1);
    CHECK(!venc_rule_statement(&r, 1, 8000, 2 * s) && r.fec == 1);  // up: the hold-off starts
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
  return check_done("venc");
}
