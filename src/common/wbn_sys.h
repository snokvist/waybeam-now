// SPDX-License-Identifier: GPL-2.0-or-later
// What wbn_rc and wbn_osd share: the monotonic clock, a raw UART at any
// baud (termios2 + BOTHER), and stop/stats signals that cannot be missed
// around ppoll().
#pragma once
#include <signal.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint64_t wbn_now_us(void);

// dev raw 8N1 at baud, non-blocking, nothing inherited from earlier users
// (no flow control). The fd, or -1 with the reason on stderr after `who`.
int wbn_uart_open(const char* who, const char* dev, unsigned baud);

// A non-blocking UDP socket bound to addr:port. The fd; -2 when addr is not
// an IPv4 address (a usage error), -1 when the socket or bind failed; the
// reason on stderr after `who`.
int wbn_udp_bind(const char* who, const char* addr, unsigned port);

// Set by TERM/INT/HUP/QUIT and by USR1.
extern volatile sig_atomic_t wbn_stop, wbn_stats;
// Installs the handlers, ignores SIGPIPE and blocks the five signals; *wait
// is the mask to pass to ppoll(), with them open even if the parent had
// blocked them. A signal can then only land inside ppoll().
void wbn_signals(sigset_t* wait);
// ppoll() delivers a signal only when it sleeps; with an fd always ready a
// stop would wait. Call after each ppoll(): sets wbn_stop if one is pending.
void wbn_stop_pending(void);

#ifdef __cplusplus
}
#endif
