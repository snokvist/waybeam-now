// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_rc: the camera's CRSF RC relay. RC frames from the ground (UDP, through
// now_link's tunnel at 10.5.0.1:14550, D32) go to the flight controller's
// UART verbatim; the FC's CRSF telemetry goes back to the RC sender. No
// failsafe of its own: when RC stops, nothing is written and the FC's RX-loss
// failsafe takes over. With --osd it also draws its own OSD (rc_osd.h) into
// wbn_osd's UDP input; without --uart it has no UART at all (the camera
// control modes). stdout is NDJSON and printed with blocking writes:
// point it at a file or /dev/null, never a pipe that can stall. Logic in
// crsf_fwd.c; the UART, clock and signals in src/common/wbn_sys.c.
#define _GNU_SOURCE  // ppoll
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "crsf_fwd.h"
#include "msp_dp.h"
#include "rc_osd.h"
#include "wbn_sys.h"

static ssize_t fd_write(void* ctx, const uint8_t* p, size_t n) { return write(*(int*)ctx, p, n); }

typedef struct {
  int sock;
  struct sockaddr_in to;  // port only; the address is the live RC owner's
  const rc_lock* lk;
  uint64_t now;
  uint64_t sent, held, errors;
  rc_osd* osd;  // NULL: no --osd
} telem;

static void telem_frame(void* ctx, const uint8_t* f, size_t n) {
  telem* t = (telem*)ctx;
  if (t->osd) rc_osd_telemetry(t->osd, f, n, t->now);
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
          "usage: wbn_rc [--uart DEV] [--osd [--no-sticks]] [--baud N] [--bind ADDR] [--port N] [--telem-port N]\n"
          "              [--lock-ms N] [--stats-s N]\n"
          "  --uart DEV       the FC's (or a CRSF device's) UART; omit it for no UART (then --osd)\n"
          "  --osd            draw RC, the link and video stats as MSP DisplayPort to wbn_osd, 127.0.0.1:14653\n"
          "  --no-sticks      leave the stick rows off that OSD\n"
          "  --baud N         default 420000\n"
          "  --bind ADDR      UDP address to listen on (default 0.0.0.0: any host may take the lock)\n"
          "  --port N         UDP port for RC in (default 14550)\n"
          "  --telem-port N   port telemetry goes to on the RC sender (default: --port)\n"
          "  --lock-ms N      another sender takes over after the owner is silent this long (default 1000)\n"
          "  --stats-s N      counters line every N s (default 10; also on SIGUSR1)\n");
}

int main(int argc, char** argv) {
  const char* dev = NULL;
  int osd_on = 0;
  static rc_osd osd;  // static: its screen copy is 1 KB
  const char* bind_addr = "0.0.0.0";
  unsigned baud = 420000, port = 14550, tport = 0, lock_ms = 1000, stats_s = 10;
  for (int i = 1; i < argc; i++) {
    const char* a = argv[i];
    const char* v = i + 1 < argc ? argv[i + 1] : NULL;
    if (!strcmp(a, "--osd")) {
      osd_on = 1;
      continue;
    }
    if (!strcmp(a, "--no-sticks")) {
      osd.no_sticks = 1;
      continue;
    }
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
  if (!baud || !port || port > 65535 || tport > 65535 || !lock_ms || !stats_s || (!dev && !osd_on)) {
    usage();
    return 2;
  }

  sigset_t wait_mask;
  wbn_signals(&wait_mask);

  int ufd = -1;  // ppoll skips a negative fd: no UART, no events
  if (dev && (ufd = wbn_uart_open("wbn_rc", dev, baud)) < 0) return 1;
  telem tl;
  memset(&tl, 0, sizeof tl);
  if ((tl.sock = wbn_udp_bind("wbn_rc", bind_addr, port)) < 0) return tl.sock == -2 ? 2 : 1;
  tl.to.sin_family = AF_INET;
  tl.to.sin_port = htons((uint16_t)tport);
  printf("{\"ev\":\"up\",\"uart\":\"%s\",\"baud\":%u,\"bind\":\"%s\",\"port\":%u,\"telem_port\":%u,\"lock_ms\":%u,"
         "\"osd\":%s}\n",
         dev ? dev : "none", baud, bind_addr, port, tport, lock_ms, osd_on ? "true" : "false");
  fflush(stdout);

  rc_lock lk = {0, 0, (uint64_t)lock_ms * 1000u};
  tl.lk = &lk;
  uart_tx tx;
  uart_rx rx;
  udp_counts uc;
  rc_seen seen;
  struct sockaddr_in osd_to;
  memset(&seen, 0, sizeof seen);
  memset(&osd_to, 0, sizeof osd_to);
  osd_to.sin_family = AF_INET;
  osd_to.sin_port = htons(MSP_DP_UDP_PORT);
  osd_to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  // venc's sidecar SUBSCRIBE: "RTPS", version 1, type 1, 2 pad (coordination
  // protocols/rtp-sidecar.md); its frames come back to the report socket.
  static const uint8_t subscribe[8] = {0x52, 0x54, 0x50, 0x53, 1, 1, 0, 0};
  int lfd = -1;
  struct sockaddr_in video_to = osd_to;
  video_to.sin_port = htons(5602);
  if (osd_on) {
    tl.osd = &osd;
    if ((lfd = wbn_udp_bind("wbn_rc", "127.0.0.1", NOW_REPORT_PORT)) < 0)
      fprintf(stderr, "wbn_rc: the OSD runs without UP, the link line, CH and the fps/Mbit/s line\n");
  }
  uint64_t next_sub = 0;
  uint64_t osd_errors = 0;
  memset(&tx, 0, sizeof tx);
  memset(&rx, 0, sizeof rx);
  memset(&uc, 0, sizeof uc);
  uint64_t dgrams = 0, owner_changes = 0, uart_rx_err = 0;
  const uint64_t t0 = wbn_now_us();
  uint64_t next_stats = t0 + (uint64_t)stats_s * 1000000u;
  uint64_t next_osd = t0;  // every 200 ms: wbn_osd's default --hz is 5

  int failed = 0;
  while (!wbn_stop && !failed) {
    struct pollfd p[2] = {{tl.sock, POLLIN, 0}, {ufd, (short)(POLLIN | (uart_tx_pending(&tx) ? POLLOUT : 0)), 0}};
    const uint64_t now0 = wbn_now_us();
    const uint64_t due = osd_on && next_osd < next_stats ? next_osd : next_stats;
    const uint64_t left_us = due > now0 ? due - now0 : 0;
    const struct timespec wait = {(time_t)(left_us / 1000000u), (long)(left_us % 1000000u) * 1000};
    if (ppoll(p, 2, &wait, &wait_mask) < 0 && errno != EINTR) {
      fprintf(stderr, "wbn_rc: ppoll: %s\n", strerror(errno));
      failed = 1;  // revents stay 0: the rest of the pass only prints stats
    }
    wbn_stop_pending();
    const uint64_t now = wbn_now_us();
    if (p[0].revents & POLLIN) {
      for (int k = 0; k < 16; k++) {  // drain, bounded
        uint8_t b[512];
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        const ssize_t n = recvfrom(tl.sock, b, sizeof b, MSG_DONTWAIT, (struct sockaddr*)&from, &fl);
        if (n <= 0) break;
        dgrams++;
        if (udp_datagram(b, (size_t)n, from.sin_addr.s_addr, now, &lk, ufd >= 0 ? &tx : NULL,
                         osd_on ? &seen : NULL, &uc) == 2) {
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
    if (osd_on && now >= next_osd) {
      next_osd = now + 200000u;
      uint8_t out[RC_OSD_MAX];
      if (lfd >= 0) {
        for (int k = 0; k < 64; k++) {  // ~20 sidecar frames and a report per tick
          uint8_t b[512];
          const ssize_t n = recv(lfd, b, sizeof b, MSG_DONTWAIT);
          if (n <= 0) break;
          rc_osd_local(&osd, b, (size_t)n, now);
        }
        if (now >= next_sub) {  // venc's subscription lives 5 s
          next_sub = now + 2000000u;
          sendto(lfd, subscribe, sizeof subscribe, MSG_DONTWAIT, (struct sockaddr*)&video_to, sizeof video_to);
        }
      }
      const size_t k = rc_osd_tick(&osd, &seen, now, out);
      if (k && sendto(tl.sock, out, k, MSG_DONTWAIT, (struct sockaddr*)&osd_to, sizeof osd_to) < 0) osd_errors++;
    }
    if (p[1].revents & (POLLERR | POLLHUP | POLLNVAL)) {
      fprintf(stderr, "wbn_rc: %s: the UART failed\n", dev);
      failed = 1;
    }
    if (now >= next_stats || wbn_stats || wbn_stop || failed) {  // a last line on the way out
      wbn_stats = 0;
      next_stats = now + (uint64_t)stats_s * 1000000u;
      char ip[INET_ADDRSTRLEN] = "";
      struct in_addr o = {lk.owner};
      if (lk.owner) inet_ntop(AF_INET, &o, ip, sizeof ip);
      printf("{\"ev\":\"stats\",\"t\":%" PRIu64 ",\"owner\":\"%s\",\"owner_live\":%s,\"owner_changes\":%" PRIu64
             ",\"udp\":{\"dgrams\":%" PRIu64 ",\"rc\":%" PRIu64 ",\"bad\":%" PRIu64 ",\"bad_addr\":%" PRIu64
             ",\"bad_len\":%" PRIu64 ",\"other\":%" PRIu64 ",\"locked_out\":%" PRIu64 ",\"linkstats\":%" PRIu64 "}"
             ",\"uart_tx\":{\"written\":%" PRIu64 ",\"short\":%" PRIu64 ",\"replaced\":%" PRIu64 ",\"errors\":%" PRIu64 "}"
             ",\"uart_rx\":{\"frames\":%" PRIu64 ",\"skipped\":%" PRIu64 ",\"errors\":%" PRIu64 "}"
             ",\"telem\":{\"sent\":%" PRIu64 ",\"held\":%" PRIu64 ",\"errors\":%" PRIu64 ",\"battery\":%" PRIu64 "}"
             ",\"osd\":{\"sent\":%" PRIu64 ",\"errors\":%" PRIu64 "}"
             ",\"local\":{\"reports\":%" PRIu64 ",\"rssi\":%d,\"frames\":%" PRIu64 ",\"bad\":%" PRIu64 "}}\n",
             (now - t0) / 1000000u, ip, rc_lock_active(&lk, now) ? "true" : "false", owner_changes, dgrams, uc.rc,
             uc.bad, uc.bad_addr, uc.bad_len, uc.other, uc.locked_out, uc.linkstats, tx.written, tx.shorts, tx.replaced, tx.errors,
             rx.frames, rx.skipped, uart_rx_err, tl.sent, tl.held, tl.errors, osd.bat_n, osd.sent, osd_errors,
             osd.rep_n, osd.rep.rssi_dbm, osd.vid_n, osd.local_bad);
      fflush(stdout);
    }
  }
  if (ufd >= 0) close(ufd);
  if (lfd >= 0) close(lfd);
  close(tl.sock);
  return failed;
}
