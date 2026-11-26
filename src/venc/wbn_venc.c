// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_venc: the camera's venc adaptor (ARCHITECTURE D4, D40). It reads the
// capacity statement now_link sends (docs/WIRE.md §9) and keeps venc's
// bitrate, payload ceiling and, when asked, FEC where the link needs them
// (venc_rule.h), through venc's HTTP API. It is outside the link: now_link
// only sends the statement, to whoever listens (D3, D8).
//
// - Writes go to /api/v1/live/set: applied at once, never saved, so a link
//   that flaps does not wear the flash.
// - Before a write, and every kCheckUs without one, it reads the fields back
//   and writes only those that differ. A venc that restarted (each preset
//   change restarts it) is put right within kCheckUs, and a value venc
//   already has is never written again (a bitrate write is an IDR on Star6E,
//   an FEC toggle one on Star6E and Maruko).
// - While venc does not answer, or refuses, it tries again every kRetryUs.
// - Until the first statement it does nothing: without a running now_link
//   venc is left as it is.
#define _GNU_SOURCE  // ppoll
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "venc_rule.h"
#include "wbn_sys.h"

#define kCheckUs 10000000u
#define kRetryUs 1000000u

// The value in venc's answer to /api/v1/get?FIELD, `{"ok":true,"data":
// {"field":"...","value":V}}`: a number, or true/false as 1/0. -1: no answer,
// an error, or neither.
static long venc_value(const struct sockaddr_in* venc, const char* field) {
  char path[96], b[512];
  snprintf(path, sizeof path, "/api/v1/get?%s", field);
  if (!wbn_http_get(venc, path, b, sizeof b) || !strstr(b, "\"ok\":true")) return -1;
  const char* v = strstr(b, "\"value\":");
  if (!v) return -1;
  v += 8;
  if (!strncmp(v, "true", 4)) return 1;
  if (!strncmp(v, "false", 5)) return 0;
  char* end;
  const long n = strtol(v, &end, 10);
  return end == v || n < 0 ? -1 : n;
}

// Reads what venc has and writes what differs from the rule. 1: venc has
// it all now; 0: it did not answer, or refused the write.
static int venc_sync(const struct sockaddr_in* venc, const venc_rule* r) {
  char q[160] = "/api/v1/live/set?";
  const size_t q0 = strlen(q);
  size_t n = q0;
  const unsigned payload_min = venc_payload_min(r->bitrate_kbps);
  const long bitrate = venc_value(venc, "video0.bitrate");
  const long fec = r->fec < 0 ? 0 : venc_value(venc, "outgoing.fec");
  const long payload = payload_min ? venc_value(venc, "outgoing.max_payload_size") : 0;
  if (bitrate < 0 || fec < 0 || payload < 0) return 0;
  if ((uint32_t)bitrate != r->bitrate_kbps)
    n += (size_t)snprintf(q + n, sizeof q - n, "video0.bitrate=%" PRIu32 "&", r->bitrate_kbps);
  if (r->fec >= 0 && fec != r->fec) n += (size_t)snprintf(q + n, sizeof q - n, "outgoing.fec=%s&", r->fec ? "true" : "false");
  if ((unsigned)payload < payload_min) n += (size_t)snprintf(q + n, sizeof q - n, "outgoing.max_payload_size=%u&", payload_min);
  if (n == q0) return 1;
  q[n - 1] = 0;  // the last '&'
  char b[512];
  const int ok = wbn_http_get(venc, q, b, sizeof b) && strstr(b, "\"ok\":true");
  if (ok) printf("{\"ev\":\"set\",\"q\":\"%s\"}\n", q + q0);
  else fprintf(stderr, "wbn_venc: venc refused %s: %.200s\n", q + q0, b);
  fflush(stdout);
  return ok;
}

// The stored mode's cap (the state directory's `cap`, kept by now_link); 8000
// without the file.
static uint32_t stored_cap(const char* dir) {
  char path[256];
  unsigned v = 0;
  snprintf(path, sizeof path, "%s/cap", dir);
  FILE* f = fopen(path, "r");
  if (f) {
    if (fscanf(f, "%6u", &v) != 1) v = 0;
    fclose(f);
  }
  return v ? v : 8000;
}

static void usage(void) {
  fprintf(stderr,
          "usage: wbn_venc [--fec-auto [--fec-hold-s N]] [--statement @NAME] [--venc ADDR:PORT] [--state DIR]\n"
          "  --fec-auto         venc's FEC follows the link: on while it is down, off once it has been up\n"
          "                     without a break for --fec-hold-s (default: FEC is left as venc has it)\n"
          "  --fec-hold-s N     that hold-off, 1..3600 s (default 10)\n"
          "  --statement @NAME  the abstract socket now_link's --statement-out sends to (default @now-stmt)\n"
          "  --venc ADDR:PORT   venc's HTTP API (default 127.0.0.1:80)\n"
          "  --state DIR        now_link's state directory (default /etc/waybeam-now/state)\n");
}

int main(int argc, char** argv) {
  const char *name = "@now-stmt", *venc_arg = "127.0.0.1:80", *state = "/etc/waybeam-now/state";
  int fec_auto = 0;
  unsigned fec_hold_s = kVencFecHoldS;
  for (int i = 1; i < argc; i++) {
    const char* a = argv[i];
    if (!strcmp(a, "--fec-auto")) {
      fec_auto = 1;
      continue;
    }
    if (i + 1 >= argc) return usage(), 2;
    if (!strcmp(a, "--fec-hold-s")) fec_hold_s = (unsigned)strtoul(argv[++i], NULL, 10);
    else if (!strcmp(a, "--statement")) name = argv[++i];
    else if (!strcmp(a, "--venc")) venc_arg = argv[++i];
    else if (!strcmp(a, "--state")) state = argv[++i];
    else return usage(), 2;
  }
  struct sockaddr_in venc;
  memset(&venc, 0, sizeof venc);
  venc.sin_family = AF_INET;
  char host[32];
  unsigned port = 0;
  if (sscanf(venc_arg, "%31[^:]:%5u", host, &port) != 2 || !port || port > 65535 ||
      inet_pton(AF_INET, host, &venc.sin_addr) != 1)
    return usage(), 2;
  venc.sin_port = htons((uint16_t)port);
  struct sockaddr_un un;
  const size_t nl = strlen(name);
  if (name[0] != '@' || nl < 2 || nl >= sizeof un.sun_path || !fec_hold_s || fec_hold_s > 3600) return usage(), 2;

  sigset_t wait_mask;
  wbn_signals(&wait_mask);
  memset(&un, 0, sizeof un);
  un.sun_family = AF_UNIX;
  memcpy(un.sun_path + 1, name + 1, nl - 1);  // abstract: a leading NUL, the exact length
  const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd < 0 || bind(fd, (const struct sockaddr*)&un, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + nl)) < 0) {
    fprintf(stderr, "wbn_venc: %s: %s\n", name, strerror(errno));
    return 1;
  }
  venc_rule r;
  venc_rule_init(&r, stored_cap(state), fec_auto, fec_hold_s);
  printf("{\"ev\":\"up\",\"statement\":\"%s\",\"venc\":\"%s\",\"cap\":%" PRIu32 ",\"fec_auto\":%s,\"fec_hold_s\":%u}\n",
         name, venc_arg, r.bitrate_kbps, fec_auto ? "true" : "false", fec_hold_s);
  fflush(stdout);

  uint64_t next = 0;  // when venc is next read back; 0: at once
  int heard = 0;      // a statement has come: now_link runs
  int synced = 1;     // the last read-back reached venc: one log line per outage
  while (!wbn_stop) {
    const uint64_t now = wbn_now_us();
    if (heard && now >= next) {
      const int ok = venc_sync(&venc, &r);
      if (ok != synced) fprintf(stderr, "wbn_venc: venc at %s %s\n", venc_arg, ok ? "answers again" : "does not answer or refuses");
      synced = ok;
      next = now + (ok ? kCheckUs : kRetryUs);
    }
    struct pollfd p = {fd, POLLIN, 0};
    const uint64_t wait = heard ? next - now : kRetryUs;
    const struct timespec ts = {(time_t)(wait / 1000000u), (long)(wait % 1000000u) * 1000};
    if (ppoll(&p, 1, &ts, &wait_mask) < 0 && errno != EINTR) {
      fprintf(stderr, "wbn_venc: ppoll: %s\n", strerror(errno));
      return 1;
    }
    wbn_stop_pending();
    uint8_t b[64];
    for (ssize_t n; (n = recv(fd, b, sizeof b, 0)) > 0;) {
      int up;
      uint32_t cap;
      if (!venc_statement(b, (size_t)n, &up, &cap)) continue;
      if (venc_rule_statement(&r, up, cap, wbn_now_us())) next = 0;
      heard = 1;
    }
  }
  close(fd);
  return 0;
}
