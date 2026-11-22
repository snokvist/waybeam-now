// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_rc: the camera's CRSF RC relay. RC frames from the ground (UDP, through
// now_link's tunnel at 10.5.0.1:14550, D32) go to the flight controller's
// UART verbatim; the FC's CRSF telemetry goes back to the RC sender. No
// failsafe of its own: when RC stops, nothing is written and the FC's RX-loss
// failsafe takes over. stdout is NDJSON and printed with blocking writes:
// point it at a file or /dev/null, never a pipe that can stall. Logic in
// crsf_fwd.c; UART setup from waybeam-hub 69f98d6 src/mod_telemetry.c uart_open.
#define _GNU_SOURCE  // ppoll
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

// termios2 + BOTHER for 420000 baud; <asm/termbits.h> and <termios.h>
// conflict, so only the former.
#include <asm/termbits.h>
#ifndef BOTHER
#define BOTHER 0010000
#endif
#ifndef TCGETS2  // musl's headers leave these out
#define TCGETS2 _IOR('T', 0x2A, struct termios2)
#endif
#ifndef TCSETS2
#define TCSETS2 _IOW('T', 0x2B, struct termios2)
#endif

#include "crsf_fwd.h"

static volatile sig_atomic_t g_stop, g_stats;
static void on_stop(int s) { (void)s; g_stop = 1; }
static void on_usr1(int s) { (void)s; g_stats = 1; }

static uint64_t now_us(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

static int uart_open(const char* dev, unsigned baud) {
  const int fd = open(dev, O_RDWR | O_NOCTTY | O_NONBLOCK);
  if (fd < 0) {
    fprintf(stderr, "wbn_rc: %s: %s\n", dev, strerror(errno));
    return -1;
  }
  struct termios2 tio;
  memset(&tio, 0, sizeof tio);
  if (ioctl(fd, TCGETS2, &tio) < 0) {
    fprintf(stderr, "wbn_rc: %s: TCGETS2: %s\n", dev, strerror(errno));
    close(fd);
    return -1;
  }
  // Every mode word set whole: nothing inherited (flow control would hold RC
  // indefinitely). TCGETS2 above keeps c_line and checks it is a tty.
  tio.c_cflag = BOTHER | CS8 | CLOCAL | CREAD;
  tio.c_iflag = tio.c_oflag = tio.c_lflag = 0;
  tio.c_ispeed = tio.c_ospeed = baud;
  tio.c_cc[VMIN] = tio.c_cc[VTIME] = 0;
  if (ioctl(fd, TCSETS2, &tio) < 0) {
    fprintf(stderr, "wbn_rc: %s: TCSETS2 %u baud: %s\n", dev, baud, strerror(errno));
    close(fd);
    return -1;
  }
  return fd;
}

static ssize_t fd_write(void* ctx, const uint8_t* p, size_t n) { return write(*(int*)ctx, p, n); }

typedef struct {
  int sock;
  struct sockaddr_in to;  // port only; the address is the live RC owner's
  const rc_lock* lk;
  uint64_t now;
  uint64_t sent, held, errors;
} telem;

static void telem_frame(void* ctx, const uint8_t* f, size_t n) {
  telem* t = (telem*)ctx;
  t->to.sin_addr.s_addr = rc_lock_active(t->lk, t->now);
  if (!t->to.sin_addr.s_addr) {
    t->held++;  // no RC sender heard lately: nowhere to send it
    return;
  }
  if (sendto(t->sock, f, n, MSG_DONTWAIT, (struct sockaddr*)&t->to, sizeof t->to) < 0) t->errors++;
  else t->sent++;
}

static void usage(void) {
  fprintf(stderr,
          "usage: wbn_rc [--uart DEV] [--baud N] [--bind ADDR] [--port N] [--telem-port N]\n"
          "              [--lock-ms N] [--stats-s N]\n"
          "  --uart DEV       the FC's CRSF UART (default /dev/ttyS2)\n"
          "  --baud N         default 420000\n"
          "  --bind ADDR      UDP address to listen on (default 0.0.0.0: any host may take the lock)\n"
          "  --port N         UDP port for RC in (default 14550)\n"
          "  --telem-port N   port telemetry goes to on the RC sender (default: --port)\n"
          "  --lock-ms N      another sender takes over after the owner is silent this long (default 1000)\n"
          "  --stats-s N      counters line every N s (default 10; also on SIGUSR1)\n");
}

int main(int argc, char** argv) {
  const char* dev = "/dev/ttyS2";
  const char* bind_addr = "0.0.0.0";
  unsigned baud = 420000, port = 14550, tport = 0, lock_ms = 1000, stats_s = 10;
  for (int i = 1; i < argc; i++) {
    const char* a = argv[i];
    const char* v = i + 1 < argc ? argv[i + 1] : NULL;
    if (!v || a[0] != '-') {
      usage();
      return 2;
    }
    if (!strcmp(a, "--uart")) dev = v;
    else if (!strcmp(a, "--bind")) bind_addr = v;
    else if (!strcmp(a, "--baud")) baud = (unsigned)strtoul(v, NULL, 10);
    else if (!strcmp(a, "--port")) port = (unsigned)strtoul(v, NULL, 10);
    else if (!strcmp(a, "--telem-port")) tport = (unsigned)strtoul(v, NULL, 10);
    else if (!strcmp(a, "--lock-ms")) lock_ms = (unsigned)strtoul(v, NULL, 10);
    else if (!strcmp(a, "--stats-s")) stats_s = (unsigned)strtoul(v, NULL, 10);
    else {
      usage();
      return 2;
    }
    i++;
  }
  if (!tport) tport = port;
  if (!baud || !port || port > 65535 || tport > 65535 || !lock_ms || !stats_s) {
    usage();
    return 2;
  }

  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_handler = on_stop;
  sigaction(SIGTERM, &sa, NULL);
  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGHUP, &sa, NULL);
  sigaction(SIGQUIT, &sa, NULL);
  sa.sa_handler = on_usr1;
  sigaction(SIGUSR1, &sa, NULL);
  signal(SIGPIPE, SIG_IGN);
  // Blocked except inside ppoll(): a signal can only land there, so none is
  // missed between the g_stop check and the wait.
  sigset_t block, wait_mask;
  sigemptyset(&block);
  sigaddset(&block, SIGTERM);
  sigaddset(&block, SIGINT);
  sigaddset(&block, SIGHUP);
  sigaddset(&block, SIGQUIT);
  sigaddset(&block, SIGUSR1);
  sigprocmask(SIG_BLOCK, &block, &wait_mask);
  for (int s = 1; s < 32; s++)  // open in ppoll even if the parent blocked them
    if (sigismember(&block, s)) sigdelset(&wait_mask, s);

  int ufd = uart_open(dev, baud);
  if (ufd < 0) return 1;
  telem tl;
  memset(&tl, 0, sizeof tl);
  tl.sock = socket(AF_INET, SOCK_DGRAM, 0);
  struct sockaddr_in sin;
  memset(&sin, 0, sizeof sin);
  sin.sin_family = AF_INET;
  sin.sin_port = htons((uint16_t)port);
  if (tl.sock < 0 || inet_pton(AF_INET, bind_addr, &sin.sin_addr) != 1 ||
      bind(tl.sock, (struct sockaddr*)&sin, sizeof sin) < 0) {
    fprintf(stderr, "wbn_rc: UDP %s:%u: %s\n", bind_addr, port, strerror(errno));
    return 1;
  }
  tl.to.sin_family = AF_INET;
  tl.to.sin_port = htons((uint16_t)tport);
  printf("{\"ev\":\"up\",\"uart\":\"%s\",\"baud\":%u,\"bind\":\"%s\",\"port\":%u,\"telem_port\":%u,\"lock_ms\":%u}\n",
         dev, baud, bind_addr, port, tport, lock_ms);
  fflush(stdout);

  rc_lock lk = {0, 0, (uint64_t)lock_ms * 1000u};
  tl.lk = &lk;
  uart_tx tx;
  uart_rx rx;
  udp_counts uc;
  memset(&tx, 0, sizeof tx);
  memset(&rx, 0, sizeof rx);
  memset(&uc, 0, sizeof uc);
  uint64_t dgrams = 0, owner_changes = 0, uart_rx_err = 0;
  const uint64_t t0 = now_us();
  uint64_t next_stats = t0 + (uint64_t)stats_s * 1000000u;

  int failed = 0;
  while (!g_stop && !failed) {
    struct pollfd p[2] = {{tl.sock, POLLIN, 0}, {ufd, (short)(POLLIN | (uart_tx_pending(&tx) ? POLLOUT : 0)), 0}};
    const uint64_t now0 = now_us();
    const uint64_t left_us = next_stats > now0 ? next_stats - now0 : 0;
    const struct timespec wait = {(time_t)(left_us / 1000000u), (long)(left_us % 1000000u) * 1000};
    if (ppoll(p, 2, &wait, &wait_mask) < 0 && errno != EINTR) {
      fprintf(stderr, "wbn_rc: ppoll: %s\n", strerror(errno));
      failed = 1;  // revents stay 0: the rest of the pass only prints stats
    }
    // ppoll delivers a signal only when it sleeps; under a constant stream of
    // ready fds a stop request would wait, so look for one here too.
    sigset_t pend;
    if (!sigpending(&pend) && (sigismember(&pend, SIGTERM) || sigismember(&pend, SIGINT) ||
                               sigismember(&pend, SIGHUP) || sigismember(&pend, SIGQUIT)))
      g_stop = 1;
    const uint64_t now = now_us();
    if (p[0].revents & POLLIN) {
      for (int k = 0; k < 16; k++) {  // drain, bounded
        uint8_t b[512];
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        const ssize_t n = recvfrom(tl.sock, b, sizeof b, MSG_DONTWAIT, (struct sockaddr*)&from, &fl);
        if (n <= 0) break;
        dgrams++;
        if (udp_datagram(b, (size_t)n, from.sin_addr.s_addr, now, &lk, &tx, &uc) == 2) {
          owner_changes++;
          char ip[INET_ADDRSTRLEN];
          inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
          printf("{\"ev\":\"owner\",\"ip\":\"%s\"}\n", ip);
          fflush(stdout);
        }
      }
    }
    // What is left waits for POLLOUT; an error ends the run (a restart gives the FC a gap).
    if (uart_tx_pending(&tx) && uart_tx_flush(&tx, fd_write, &ufd) < 0) {
      fprintf(stderr, "wbn_rc: %s: write: %s\n", dev, strerror(errno));
      failed = 1;
    }
    if (p[1].revents & POLLIN) {
      uint8_t b[256];
      const ssize_t n = read(ufd, b, sizeof b);
      tl.now = now;  // telemetry stops while the owner is silent
      if (n > 0) uart_rx_feed(&rx, b, (size_t)n, telem_frame, &tl);
      else if (n < 0 && errno != EAGAIN && errno != EINTR) uart_rx_err++;
    }
    if (p[1].revents & (POLLERR | POLLHUP | POLLNVAL)) {
      fprintf(stderr, "wbn_rc: %s: the UART failed\n", dev);
      failed = 1;
    }
    if (now >= next_stats || g_stats || g_stop || failed) {  // a last line on the way out
      g_stats = 0;
      next_stats = now + (uint64_t)stats_s * 1000000u;
      char ip[INET_ADDRSTRLEN] = "";
      struct in_addr o = {lk.owner};
      if (lk.owner) inet_ntop(AF_INET, &o, ip, sizeof ip);
      printf("{\"ev\":\"stats\",\"t\":%" PRIu64 ",\"owner\":\"%s\",\"owner_live\":%s,\"owner_changes\":%" PRIu64
             ",\"udp\":{\"dgrams\":%" PRIu64 ",\"rc\":%" PRIu64 ",\"bad\":%" PRIu64 ",\"bad_addr\":%" PRIu64
             ",\"bad_len\":%" PRIu64 ",\"other\":%" PRIu64 ",\"locked_out\":%" PRIu64 "}"
             ",\"uart_tx\":{\"written\":%" PRIu64 ",\"short\":%" PRIu64 ",\"replaced\":%" PRIu64 ",\"errors\":%" PRIu64 "}"
             ",\"uart_rx\":{\"frames\":%" PRIu64 ",\"skipped\":%" PRIu64 ",\"errors\":%" PRIu64 "}"
             ",\"telem\":{\"sent\":%" PRIu64 ",\"held\":%" PRIu64 ",\"errors\":%" PRIu64 "}}\n",
             (now - t0) / 1000000u, ip, rc_lock_active(&lk, now) ? "true" : "false", owner_changes, dgrams, uc.rc,
             uc.bad, uc.bad_addr, uc.bad_len, uc.other, uc.locked_out, tx.written, tx.shorts, tx.replaced, tx.errors,
             rx.frames, rx.skipped, uart_rx_err, tl.sent, tl.held, tl.errors);
      fflush(stdout);
    }
  }
  close(ufd);
  close(tl.sock);
  return failed;
}
