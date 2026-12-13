// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_rc's own OSD (rc_osd.h).
#include "rc_osd.h"

#include <stdio.h>
#include <string.h>

#include "msp_dp.h"

void rc_osd_telemetry(rc_osd* o, const uint8_t* f, size_t n, uint64_t now_us) {
  if (n >= 12 && f[2] == CRSF_TYPE_BATTERY) {  // addr len type + 8 payload + CRC
    o->bat_dv = (uint16_t)(f[3] << 8 | f[4]);
    o->bat_us = now_us;
    o->bat_n++;
  }
}

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

void rc_osd_local(rc_osd* o, const uint8_t* p, size_t n, uint64_t now_us) {
  if (now_report_decode(p, n, &o->rep)) {
    o->rep_us = now_us;
    o->rep_n++;
  } else if (n >= 52 && !memcmp(p, "RTPS\1\2\0", 7)) {
    // A sidecar FRAME, version 1, stream 0 (big-endian): base 52 bytes;
    // ENC_INFO (flag 0x02) is always the first trailer, frame_size_bytes first.
    o->vid_n++;
    o->vid_us = now_us;
    if ((p[7] & 0x02) && n >= 56) o->vid_bytes += be32(p + 52);
  } else {
    o->local_bad++;
  }
}

// CRSF ticks (172..1811, 992 centre) to microseconds (988..2012, 1500).
static int us(uint16_t t) { return 1500 + ((int)t - 992) * 5 / 8; }

typedef struct {
  uint8_t* out;
  size_t len;
} burst;

static void put(burst* b, uint8_t sub, int row, int col, uint8_t attr, const char* s) {
  uint8_t pl[4 + RC_OSD_COLS];
  size_t n = 1;
  pl[0] = sub;
  if (sub == DP_WRITE_STRING) {
    const size_t k = strlen(s);
    pl[1] = (uint8_t)row;
    pl[2] = (uint8_t)col;
    pl[3] = attr;
    memcpy(pl + 4, s, k);
    n = 4 + k;
  }
  b->len += msp_frame(b->out + b->len, '>', MSP_DISPLAYPORT, pl, (uint8_t)n);
}

static void put_right(burst* b, int row, uint8_t attr, const char* s) {
  put(b, DP_WRITE_STRING, row, RC_OSD_COLS - 1 - (int)strlen(s), attr, s);
}

static int fresh(uint64_t n, uint64_t at_us, uint64_t now_us) { return n && now_us - at_us < RC_OSD_STALE_US; }

// The first reason's name (include/now/health.h HealthReason order).
static const char* reason(unsigned r) {
  static const char* const names[] = {"DOWN", "TXLOST", "RETRIES", "CHIPDROP", "HOSTDROP", "RXLOST", "RCPTGAP", "SCAN", "JUMP"};
  for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++)
    if (r & 1u << i) return names[i];
  return NULL;  // only bits this build does not know
}

size_t rc_osd_tick(rc_osd* o, const rc_seen* s, uint64_t now_us, uint8_t* out) {
  const uint64_t dt = now_us - o->rate_us;
  if (dt >= 1000000) {  // the rates, rounded: a window runs a tick's latency over 1 s
    if (o->rate_us) {
      o->hz = (unsigned)(((s->rc_n - o->rate_n) * 1000000u + dt / 2) / dt);
      o->fps = (unsigned)(((o->vid_n - o->vid_rate_n) * 1000000u + dt / 2) / dt);
      o->kbps = (unsigned)((o->vid_bytes * 8000u + dt / 2) / dt);
    }
    o->rate_us = now_us;
    o->rate_n = s->rc_n;
    o->vid_rate_n = o->vid_n;
    o->vid_bytes = 0;
  }
  burst b = {out, 0};
  char l[RC_OSD_COLS + 1];
  put(&b, DP_CLEAR_SCREEN, 0, 0, 0, NULL);
  // Each item has its place and reads "--" when unknown (rc_osd.h); only the
  // warnings, LINK and RC LOST, come and go. Left, the link: DN, UP, RC, LINK.
  if (fresh(s->ls_n, s->ls_us, now_us))
    snprintf(l, sizeof l, "%c%c%d %c%d", RC_OSD_SYM_DOWN, RC_OSD_SYM_RSSI, (int8_t)s->ls[7], RC_OSD_SYM_LQ, s->ls[8]);
  else
    snprintf(l, sizeof l, "%c%c--", RC_OSD_SYM_DOWN, RC_OSD_SYM_RSSI);
  put(&b, DP_WRITE_STRING, 0, 1, 0, l);
  const int rep = fresh(o->rep_n, o->rep_us, now_us);
  if (rep && o->rep.rssi_dbm)
    snprintf(l, sizeof l, "%c%c%d", RC_OSD_SYM_UP, RC_OSD_SYM_RSSI, o->rep.rssi_dbm);
  else
    snprintf(l, sizeof l, "%c%c--", RC_OSD_SYM_UP, RC_OSD_SYM_RSSI);
  put(&b, DP_WRITE_STRING, 1, 1, 0, l);
  const int rc_live = s->rc_n && now_us - s->rc_us < RC_OSD_LOST_US;
  if (rc_live) snprintf(l, sizeof l, "RC %uHZ", o->hz);
  put(&b, DP_WRITE_STRING, 2, 1, 0, rc_live ? l : "RC --");
  if (rep) {
    // A scan or a jump is down by design (SCAN, JUMP): it names the second.
    const unsigned r = o->rep.reasons & 0x180u ? o->rep.reasons & 0x180u : o->rep.reasons;
    const char* why = reason(r);
    if (why) {
      snprintf(l, sizeof l, "LINK %s", why);
      put(&b, DP_WRITE_STRING, 3, 1, (r & 1) ? RC_OSD_RED : RC_OSD_AMBER, l);
    }
  }
  // Right, the camera: the video rate, CH, and a CRSF device's battery (mixed). The video rate has
  // no label, so its row ends before a ground's own top-centre overlay (now-studio's health bar).
  if (fresh(o->vid_n, o->vid_us, now_us)) {
    const unsigned dm = (o->kbps + 50) / 100;  // 0.1 Mbit/s, rounded
    snprintf(l, sizeof l, "%uFPS %u.%uMBPS", o->fps, dm / 10, dm % 10);
    put_right(&b, 0, 0, l);
  } else {
    put_right(&b, 0, o->vid_n ? RC_OSD_RED : 0, "--FPS");  // red: the encoder went silent
  }
  if (rep) snprintf(l, sizeof l, "CH %u", o->rep.channel);
  put_right(&b, 1, 0, rep ? l : "CH --");
  if (fresh(o->bat_n, o->bat_us, now_us)) {
    snprintf(l, sizeof l, "%d.%d%c", o->bat_dv / 10, o->bat_dv % 10, RC_OSD_SYM_VOLT);
    put_right(&b, 2, 0, l);
  }
  if (s->rc_n && !rc_live) put(&b, DP_WRITE_STRING, 9, (RC_OSD_COLS - 7) / 2, RC_OSD_RED | DP_ATTR_BLINK, "RC LOST");
  if (rc_live && !o->no_sticks) {
    uint16_t ch[16];
    crsf_unpack_channels(s->rc + 3, ch);
    snprintf(l, sizeof l, "A%d E%d T%d R%d", us(ch[0]), us(ch[1]), us(ch[2]), us(ch[3]));
    put(&b, DP_WRITE_STRING, 18, 1, 0, l);
    snprintf(l, sizeof l, "5:%d 6:%d 7:%d 8:%d", us(ch[4]), us(ch[5]), us(ch[6]), us(ch[7]));
    put(&b, DP_WRITE_STRING, 19, 1, 0, l);
  }
  put(&b, DP_DRAW_SCREEN, 0, 0, 0, NULL);
  // The bytes are the screen: the same bytes, the same screen.
  if (b.len == o->last_len && !memcmp(out, o->last, b.len) && now_us - o->sent_us < RC_OSD_RESEND_US) return 0;
  memcpy(o->last, out, b.len);
  o->last_len = b.len;
  o->sent_us = now_us;
  o->sent++;
  return b.len;
}
