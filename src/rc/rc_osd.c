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

// CRSF ticks (172..1811, 992 centre) to microseconds (988..2012, 1500).
static int us(uint16_t t) { return 1500 + ((int)t - 992) * 5 / 8; }

typedef struct {
  uint8_t* out;
  size_t len;
  char* text;  // every line also as "row col attr text\n": the change test
  size_t tlen;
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
    b->tlen += (size_t)snprintf(b->text + b->tlen, RC_OSD_MAX - b->tlen, "%d %d %d %s\n", row, col, attr, s);
  }
  b->len += msp_frame(b->out + b->len, '>', MSP_DISPLAYPORT, pl, (uint8_t)n);
}

size_t rc_osd_tick(rc_osd* o, const rc_seen* s, uint64_t now_us, uint8_t* out) {
  if (now_us - o->rate_us >= 1000000) {  // the RC rate, per whole second
    o->hz = o->rate_us ? (unsigned)(s->rc_n - o->rate_n) : 0;
    o->rate_us = now_us;
    o->rate_n = s->rc_n;
  }
  char text[RC_OSD_MAX];
  burst b = {out, 0, text, 0};
  char l[RC_OSD_COLS + 1];
  put(&b, DP_CLEAR_SCREEN, 0, 0, 0, NULL);
  if (s->rc_n) {
    if (s->ls_n && now_us - s->ls_us < RC_OSD_STALE_US)
      snprintf(l, sizeof l, "DN %dDBM %d%%", (int8_t)s->ls[7], s->ls[8]);
    else
      snprintf(l, sizeof l, "DN --");
    put(&b, DP_WRITE_STRING, 0, 1, 0, l);
    if (o->bat_n && now_us - o->bat_us < RC_OSD_STALE_US) {
      snprintf(l, sizeof l, "BAT %d.%dV", o->bat_dv / 10, o->bat_dv % 10);
      put(&b, DP_WRITE_STRING, 0, RC_OSD_COLS - 1 - (int)strlen(l), 0, l);
    }
    if (now_us - s->rc_us >= RC_OSD_LOST_US) {
      put(&b, DP_WRITE_STRING, 9, (RC_OSD_COLS - 7) / 2, DP_ATTR_BLINK, "RC LOST");
    } else {
      uint16_t ch[16];
      crsf_unpack_channels(s->rc + 3, ch);
      snprintf(l, sizeof l, "RC %uHZ", o->hz);
      put(&b, DP_WRITE_STRING, 1, 1, 0, l);
      snprintf(l, sizeof l, "A%d E%d T%d R%d", us(ch[0]), us(ch[1]), us(ch[2]), us(ch[3]));
      put(&b, DP_WRITE_STRING, 18, 1, 0, l);
      snprintf(l, sizeof l, "5:%d 6:%d 7:%d 8:%d", us(ch[4]), us(ch[5]), us(ch[6]), us(ch[7]));
      put(&b, DP_WRITE_STRING, 19, 1, 0, l);
    }
  }
  put(&b, DP_DRAW_SCREEN, 0, 0, 0, NULL);
  const int same = b.tlen == o->last_len && !memcmp(text, o->last, b.tlen);
  if (same && o->sent && now_us - o->sent_us < RC_OSD_RESEND_US) return 0;
  memcpy(o->last, text, b.tlen);
  o->last_len = b.tlen;
  o->sent_us = now_us;
  o->sent++;
  return b.len;
}
