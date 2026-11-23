// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_rc's forwarding logic, without sockets or a UART: CRSF frame checks,
// the RC source lock, the UART write queue and the UART stream parser.
// Logic from waybeam-hub 69f98d6 src/mod_telemetry.c and src/mod_crsf.c
// (relicensed GPL-2.0-or-later by their author for waybeam-now), changed to
// forward frames verbatim (coordination protocols/crsf-rc.md) and to fix
// three hub defects: a frame cut on EAGAIN, a lock table that never ages, a
// telemetry target that is never re-learned.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
  CRSF_ADDR_FC = 0xC8,   // the flight controller: the only RC address Betaflight takes
  CRSF_ADDR_RADIO = 0xEA,
  CRSF_ADDR_RX = 0xEC,
  CRSF_ADDR_TX = 0xEE,
  CRSF_TYPE_RC = 0x16,   // RC channels packed, 22-byte payload
  CRSF_RC_LEN = 24,      // its len field: type + payload + CRC
  CRSF_TYPE_LINK_STATS = 0x14,  // LINK_STATISTICS, 10-byte payload (coordination crsf-rc.md)
  CRSF_LINK_STATS_LEN = 12,
  CRSF_TYPE_BATTERY = 0x08,     // BATTERY_SENSOR: voltage dV (u16 BE), current dA, mAh (u24), %
  CRSF_MAX_FRAME = 64,   // addr + len + up to 62
};

// CRC-8, polynomial 0xD5, over type + payload. A bitwise loop: no table to
// keep in step with the four drift-checked ones.
uint8_t crsf_crc8(const uint8_t* p, size_t n);
// The 16 11-bit channels of an RC payload (22 bytes), and back. From
// waybeam-hub 69f98d6 src/mod_crsf.c (relicensed GPL-2.0-or-later).
void crsf_unpack_channels(const uint8_t payload[22], uint16_t ch[16]);
void crsf_pack_channels(const uint16_t ch[16], uint8_t payload[22]);

// The frame at p (avail bytes): its total length when whole and its CRC
// good; 0 when more bytes are needed; -1 when it cannot be a frame (len out
// of range, or a bad CRC).
int crsf_frame(const uint8_t* p, size_t avail);

// The RC source lock: one owner; another sender takes over once the owner
// has been silent for timeout_us.
typedef struct {
  uint32_t owner;  // IPv4, network order; 0: none yet
  uint64_t last_us;
  uint64_t timeout_us;
} rc_lock;
// 1: accepted (2: accepted and the owner changed); 0: someone else owns it.
int rc_lock_accept(rc_lock* l, uint32_t ip, uint64_t now_us);
// The owner, while it is heard: where telemetry goes. 0 when silent.
uint32_t rc_lock_active(const rc_lock* l, uint64_t now_us);

// The UART write queue. A frame that has started is always finished first;
// a newer frame replaces only one that has had no byte written.
typedef ssize_t (*uart_write_fn)(void* ctx, const uint8_t* p, size_t n);
typedef struct {
  uint8_t cur[CRSF_MAX_FRAME], next[CRSF_MAX_FRAME];
  size_t cur_len, cur_off, next_len;
  uint64_t written, shorts, replaced, errors;
} uart_tx;
void uart_tx_offer(uart_tx* q, const uint8_t* f, size_t n);
// Writes until done or the UART would block. 1: more to write (wait for
// POLLOUT); 0: empty; -1: the UART failed (a write error other than EAGAIN or
// EINTR). The caller must stop: a frame cut by an error and followed straight
// by the next one reads to the FC as a single frame that can pass its CRC.
int uart_tx_flush(uart_tx* q, uart_write_fn wr, void* ctx);
static inline int uart_tx_pending(const uart_tx* q) { return q->cur_len != 0; }

// What the OSD is drawn from (rc_osd.h): the last RC frame taken, and the
// last LINK_STATISTICS payload from the RC owner, with when and how many.
typedef struct {
  uint8_t rc[CRSF_RC_LEN + 2];
  uint64_t rc_us, rc_n;
  uint8_t ls[CRSF_LINK_STATS_LEN - 2];
  uint64_t ls_us, ls_n;
} rc_seen;

// One datagram from `ip`: each RC frame for the FC is offered to the queue
// (none: no UART), verbatim. A frame that does not check ends the datagram.
// Only an RC frame takes or refreshes the lock (as the hub): a sender of
// anything else cannot lock the ground out. A LINK_STATISTICS frame is kept
// in `s` (may be NULL) only from the owner while it is heard, never queued.
// Returns rc_lock_accept's result for the datagram's first RC frame (2: the
// owner changed), or 0 if it held none or was refused. A refused datagram is
// dropped whole: frames before its first RC frame are still counted
// (bad_addr, other, ...), the rest only as locked_out.
typedef struct {
  uint64_t rc, bad, bad_addr, bad_len, other, locked_out, linkstats;
} udp_counts;
int udp_datagram(const uint8_t* p, size_t n, uint32_t ip, uint64_t now_us, rc_lock* l, uart_tx* q,
                 rc_seen* s, udp_counts* c);

// The UART's byte stream from the FC: whole frames are passed to `emit`; a
// byte that cannot start a frame (not one of the four CRSF_ADDR_*, or no frame
// there) is skipped (resync). The address check keeps a stray length byte from
// stalling the stream for up to 62 bytes; frames from other addresses are dropped.
typedef void (*frame_fn)(void* ctx, const uint8_t* f, size_t n);
typedef struct {
  uint8_t buf[256];
  size_t len;
  uint64_t frames, skipped;
} uart_rx;
void uart_rx_feed(uart_rx* r, const uint8_t* p, size_t n, frame_fn emit, void* ctx);

#ifdef __cplusplus
}
#endif
