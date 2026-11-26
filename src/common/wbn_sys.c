// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_sys.h. uart_open from waybeam-hub 69f98d6 src/mod_telemetry.c.
#include "wbn_sys.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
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

int wbn_inet_parse(const char* s, struct sockaddr_in* a) {
  char host[64];
  unsigned port = 0;
  memset(a, 0, sizeof *a);
  a->sin_family = AF_INET;
  if (sscanf(s, "%63[^:]:%5u", host, &port) != 2 || !port || port > 65535 || inet_pton(AF_INET, host, &a->sin_addr) != 1)
    return -1;
  a->sin_port = htons((uint16_t)port);
  return 0;
}

size_t wbn_http_get(const struct sockaddr_in* to, const char* path, char* b, size_t cap) {
  size_t n = 0;
  char req[256];
  const int rl = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: localhost\r\n\r\n", path);
  const int s = rl > 0 && (size_t)rl < sizeof req ? socket(AF_INET, SOCK_STREAM, 0) : -1;
  if (s >= 0) {
    const uint64_t until = wbn_now_us() + 500000u;
    struct timeval tv = {0, 300000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (!connect(s, (const struct sockaddr*)to, sizeof *to) && send(s, req, (size_t)rl, MSG_NOSIGNAL) == rl) {
      for (uint64_t now; n < cap - 1 && (now = wbn_now_us()) < until;) {
        tv.tv_usec = (suseconds_t)(until - now);  // each read waits only for what is left
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        const ssize_t k = recv(s, b + n, cap - 1 - n, 0);
        if (k <= 0) break;
        n += (size_t)k;
      }
    }
    close(s);
  }
  b[n] = 0;
  return n;
}

uint64_t wbn_now_us(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

int wbn_uart_open(const char* who, const char* dev, unsigned baud) {
  const int fd = open(dev, O_RDWR | O_NOCTTY | O_NONBLOCK);
  if (fd < 0) {
    fprintf(stderr, "%s: %s: %s\n", who, dev, strerror(errno));
    return -1;
  }
  struct termios2 tio;
  memset(&tio, 0, sizeof tio);
  if (ioctl(fd, TCGETS2, &tio) < 0) {
    fprintf(stderr, "%s: %s: TCGETS2: %s\n", who, dev, strerror(errno));
    close(fd);
    return -1;
  }
  // Every mode word set whole: nothing inherited (flow control would hold
  // writes indefinitely). TCGETS2 above keeps c_line and checks it is a tty.
  tio.c_cflag = BOTHER | CS8 | CLOCAL | CREAD;
  tio.c_iflag = tio.c_oflag = tio.c_lflag = 0;
  tio.c_ispeed = tio.c_ospeed = baud;
  tio.c_cc[VMIN] = tio.c_cc[VTIME] = 0;
  if (ioctl(fd, TCSETS2, &tio) < 0) {
    fprintf(stderr, "%s: %s: TCSETS2 %u baud: %s\n", who, dev, baud, strerror(errno));
    close(fd);
    return -1;
  }
  return fd;
}

int wbn_udp_bind(const char* who, const char* addr, unsigned port) {
  struct sockaddr_in sin;
  memset(&sin, 0, sizeof sin);
  sin.sin_family = AF_INET;
  sin.sin_port = htons((uint16_t)port);
  if (inet_pton(AF_INET, addr, &sin.sin_addr) != 1) {
    fprintf(stderr, "%s: --bind %s: not an IPv4 address\n", who, addr);
    return -2;
  }
  const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
  if (fd < 0 || bind(fd, (struct sockaddr*)&sin, sizeof sin) < 0) {
    fprintf(stderr, "%s: UDP %s:%u: %s\n", who, addr, port, strerror(errno));
    if (fd >= 0) close(fd);
    return -1;
  }
  return fd;
}

volatile sig_atomic_t wbn_stop, wbn_stats;
static void on_stop(int s) { (void)s; wbn_stop = 1; }
static void on_usr1(int s) { (void)s; wbn_stats = 1; }
static const int kStop[] = {SIGTERM, SIGINT, SIGHUP, SIGQUIT};

void wbn_signals(sigset_t* wait) {
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_handler = on_stop;
  sigset_t block;
  sigemptyset(&block);
  for (unsigned i = 0; i < sizeof kStop / sizeof *kStop; i++) {
    sigaction(kStop[i], &sa, NULL);
    sigaddset(&block, kStop[i]);
  }
  sa.sa_handler = on_usr1;
  sigaction(SIGUSR1, &sa, NULL);
  sigaddset(&block, SIGUSR1);
  signal(SIGPIPE, SIG_IGN);
  sigprocmask(SIG_BLOCK, &block, wait);
  for (unsigned i = 0; i < sizeof kStop / sizeof *kStop; i++) sigdelset(wait, kStop[i]);
  sigdelset(wait, SIGUSR1);
}

void wbn_stop_pending(void) {
  sigset_t p;
  if (sigpending(&p)) return;
  for (unsigned i = 0; i < sizeof kStop / sizeof *kStop; i++)
    if (sigismember(&p, kStop[i])) wbn_stop = 1;
}
