// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_rc's forwarding logic (crsf_fwd.h).
#include "crsf_fwd.h"

#include <errno.h>
#include <string.h>

uint8_t crsf_crc8(const uint8_t* p, size_t n) {
  uint8_t crc = 0;
  while (n--) {
    crc ^= *p++;
    for (int b = 0; b < 8; b++) crc = (uint8_t)(crc & 0x80 ? (crc << 1) ^ 0xD5 : crc << 1);
  }
  return crc;
}

void crsf_unpack_channels(const uint8_t payload[22], uint16_t ch[16]) {
  uint32_t bit = 0;
  for (int i = 0; i < 16; i++, bit += 11) {
    const uint32_t at = bit >> 3, off = bit & 7;
    uint32_t v = (uint32_t)(payload[at] >> off);
    if (at + 1 < 22) v |= (uint32_t)payload[at + 1] << (8 - off);
    if (off >= 6 && at + 2 < 22) v |= (uint32_t)payload[at + 2] << (16 - off);
    ch[i] = (uint16_t)(v & 0x7FF);
  }
}

void crsf_pack_channels(const uint16_t ch[16], uint8_t payload[22]) {
  memset(payload, 0, 22);
  uint32_t bit = 0;
  for (int i = 0; i < 16; i++, bit += 11) {
    const uint32_t at = bit >> 3, off = bit & 7, v = ch[i] & 0x7FFu;
    payload[at] |= (uint8_t)(v << off);
    if (at + 1 < 22) payload[at + 1] |= (uint8_t)(v >> (8 - off));
    if (off >= 6 && at + 2 < 22) payload[at + 2] |= (uint8_t)(v >> (16 - off));
  }
}

int crsf_frame(const uint8_t* p, size_t avail) {
  if (avail < 2) return 0;
  const size_t len = p[1], total = len + 2;
  if (len < 2 || total > CRSF_MAX_FRAME) return -1;
  if (avail < total) return 0;
  return crsf_crc8(p + 2, len - 1) == p[total - 1] ? (int)total : -1;
}

int rc_lock_accept(rc_lock* l, uint32_t ip, uint64_t now_us) {
  if (l->owner && ip != l->owner && now_us - l->last_us < l->timeout_us) return 0;
  const int changed = ip != l->owner;
  l->owner = ip;
  l->last_us = now_us;
  return changed ? 2 : 1;
}

uint32_t rc_lock_active(const rc_lock* l, uint64_t now_us) {
  return l->owner && now_us - l->last_us < l->timeout_us ? l->owner : 0;
}

void uart_tx_offer(uart_tx* q, const uint8_t* f, size_t n) {
  if (!q->cur_len || !q->cur_off) {  // empty, or nothing of it written yet
    if (q->cur_len) q->replaced++;
    memcpy(q->cur, f, n);
    q->cur_len = n;
    q->cur_off = 0;
    return;
  }
  if (q->next_len) q->replaced++;  // started: this one waits behind it, newest wins
  memcpy(q->next, f, n);
  q->next_len = n;
}

int uart_tx_flush(uart_tx* q, uart_write_fn wr, void* ctx) {
  while (q->cur_len) {
    const ssize_t w = wr(ctx, q->cur + q->cur_off, q->cur_len - q->cur_off);
    if (w < 0) {
      if (errno == EINTR) continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK) return 1;
      q->errors++;
      return -1;
    }
    if ((size_t)w < q->cur_len - q->cur_off) {
      q->shorts++;
      q->cur_off += (size_t)w;
      return 1;
    }
    q->written++;
    q->cur_len = q->next_len;
    q->cur_off = 0;
    if (q->next_len) memcpy(q->cur, q->next, q->next_len);
    q->next_len = 0;
  }
  return 0;
}

int udp_datagram(const uint8_t* p, size_t n, uint32_t ip, uint64_t now_us, rc_lock* l, uart_tx* q,
                 rc_seen* s, udp_counts* c) {
  int acc = -1;  // -1: no RC frame yet
  while (n) {
    const int t = crsf_frame(p, n);
    if (t <= 0) {  // truncated or broken: the rest of the datagram cannot be trusted
      c->bad++;
      break;
    }
    if (p[0] != CRSF_ADDR_FC) c->bad_addr++;
    else if (p[2] == CRSF_TYPE_LINK_STATS && p[1] == CRSF_LINK_STATS_LEN && rc_lock_active(l, now_us) == ip) {
      c->linkstats++;
      if (s) {
        memcpy(s->ls, p + 3, sizeof s->ls);
        s->ls_us = now_us;
        s->ls_n++;
      }
    } else if (p[2] != CRSF_TYPE_RC) c->other++;
    else if (p[1] != CRSF_RC_LEN) c->bad_len++;
    else {
      if (acc < 0 && !(acc = rc_lock_accept(l, ip, now_us))) {
        c->locked_out++;
        return 0;
      }
      c->rc++;
      if (q) uart_tx_offer(q, p, (size_t)t);
      if (s) {
        memcpy(s->rc, p, (size_t)t);
        s->rc_us = now_us;
        s->rc_n++;
      }
    }
    p += t;
    n -= (size_t)t;
  }
  return acc < 0 ? 0 : acc;
}

void uart_rx_feed(uart_rx* r, const uint8_t* p, size_t n, frame_fn emit, void* ctx) {
  while (n) {
    const size_t k = n < sizeof r->buf - r->len ? n : sizeof r->buf - r->len;
    memcpy(r->buf + r->len, p, k);
    r->len += k;
    p += k;
    n -= k;
    size_t at = 0;
    for (;;) {
      if (at == r->len) break;
      const uint8_t a = r->buf[at];
      const int addr_ok = a == CRSF_ADDR_FC || a == CRSF_ADDR_RADIO || a == CRSF_ADDR_RX || a == CRSF_ADDR_TX;
      const int t = addr_ok ? crsf_frame(r->buf + at, r->len - at) : -1;
      if (t == 0) break;
      if (t < 0) {
        r->skipped++;
        at++;
        continue;
      }
      r->frames++;
      emit(ctx, r->buf + at, (size_t)t);
      at += (size_t)t;
    }
    memmove(r->buf, r->buf + at, r->len - at);
    r->len -= at;
  }
}
