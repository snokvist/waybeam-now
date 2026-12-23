// SPDX-License-Identifier: GPL-2.0-or-later
// The camera's settings helper (ARCHITECTURE D51): what a ground asks for over
// the link (SET, WIRE §4), applied, and what is set, said back (SETTINGS).
//
// - now_link hands each new SET to @now-set and carries the text sent to
//   @now-settings; it knows no setting (D3).
// - Everything is applied by the settings page's own CGI, run as a child, so
//   its checks and its writes to the confs exist once. The child gets fixed
//   forms (set_rule.h), never the text off the air.
// - A TX power goes on trial in now_link, which takes it back by itself: this
//   program may die meanwhile. It is saved when the ground keeps it.
// - One request at a time; another meanwhile is refused.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "now/settings.h"
#include "set_rule.h"
#include "wbn_sys.h"

enum { kTickUs = 5000000, kSoonUs = 1000000, kChildUs = 30000000, kGetUs = 3000000 };  // a GET takes 0.25 s on a CV610

static const char* cgi = "/usr/share/wbn/www/cgi-bin/settings";
static const char* etc = "/etc/waybeam-now";
static struct sockaddr_in live, venc;
static set_state S;

static int un_addr(const char* name, struct sockaddr_un* un, socklen_t* len) {
  const size_t n = strlen(name);
  if (name[0] != '@' || n < 2 || n >= sizeof un->sun_path) return -1;
  memset(un, 0, sizeof *un);
  un->sun_family = AF_UNIX;
  memcpy(un->sun_path + 1, name + 1, n - 1);
  *len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + n);
  return 0;
}

// The CGI, running: its answer collects in out.
static struct {
  pid_t pid;  // 0: none
  int fd;     // its stdout; -1 once it closed it
  uint64_t until;
  char out[2048];
  size_t n;
  set_kind kind;
  int post, qdb, req;
} C = {.fd = -1};

static int cgi_start(const char* form, set_kind kind, int qdb, int req) {
  int in[2], out[2];
  if (pipe2(in, O_CLOEXEC)) return -1;
  if (pipe2(out, O_CLOEXEC)) return close(in[0]), close(in[1]), -1;
  const pid_t p = fork();
  if (p == 0) {
    if (!form) setpgid(0, 0);  // a GET starts no service: all of it can be ended
    // no blocked signals or ignored SIGPIPE: what it starts (a service) would keep them
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    signal(SIGPIPE, SIG_DFL);
    dup2(in[0], STDIN_FILENO);
    dup2(out[1], STDOUT_FILENO);
    char len[24];
    snprintf(len, sizeof len, "%zu", form ? strlen(form) : 0);
    setenv("REQUEST_METHOD", form ? "POST" : "GET", 1);
    setenv("CONTENT_LENGTH", len, 1);
    setenv("HTTP_HOST", "127.0.0.1", 1);
    setenv("HTTP_ORIGIN", "http://127.0.0.1", 1);  // the page's own origin, as the CGI wants it
    execl("/bin/sh", "sh", cgi, (char*)NULL);
    _exit(127);
  }
  close(in[0]), close(out[1]);
  if (p > 0 && form && write(in[1], form, strlen(form)) < 0) {}  // the child says why it got none
  close(in[1]);
  if (p < 0) return close(out[0]), -1;
  C.pid = p, C.fd = out[0], C.n = 0, C.out[0] = 0;
  C.until = wbn_now_us() + (form ? kChildUs : kGetUs);  // a request waits for a GET under way
  C.post = form != NULL, C.kind = kind, C.qdb = qdb, C.req = req;
  return 0;
}

// Reads what the CGI wrote. 1: it ended (ok: with exit 0 or not matters less than its answer).
static int cgi_poll(void) {
  for (ssize_t r; C.fd >= 0;) {
    char drop[256];
    const size_t room = sizeof C.out - 1 - C.n;
    struct pollfd p = {C.fd, POLLIN, 0};
    if (poll(&p, 1, 0) <= 0) break;
    r = read(C.fd, room ? C.out + C.n : drop, room ? room : sizeof drop);
    if (r <= 0) close(C.fd), C.fd = -1;
    else if (room) C.n += (size_t)r, C.out[C.n] = 0;
  }
  if (wbn_now_us() > C.until) {  // a POST's shell alone: a service it restarted is not ours to end
    kill(C.post ? C.pid : -C.pid, SIGKILL);
    if (C.fd >= 0) close(C.fd), C.fd = -1;
    C.out[0] = 0;
  }
  if (C.fd >= 0) return 0;
  int st;
  const pid_t r = waitpid(C.pid, &st, WNOHANG);
  if (!r) return 0;
  C.pid = 0;
  return 1;
}

static void answer(int n, const char* st, const char* why) { S.n = n, S.st = st, S.why = why; }

static int fec_own;  // FEC is venc's own setting, not wbn_venc's

static int take_state(void) {  // the CGI's GET; 0: it gave none
  const char *j = C.out, *q = set_json(j, "txpwr_qdb");
  if (!q) return fprintf(stderr, "wbn_set: no state from %s\n", cgi), 0;
  S.txpwr_saved = set_json_int(j, "txpwr_qdb");  // none in auto
  S.txpwr_auto = !strncmp(q, "\"auto", 5);
  S.rec_boot = set_json_int(j, "rec_boot");
  const char *card = set_json(j, "card"), *fec = set_json(j, "fec");
  S.card = card ? strncmp(card, "null", 4) != 0 : kSetUnknown;
  fec_own = fec && !strncmp(fec, "\"keep", 5);
  snprintf(S.fec, sizeof S.fec, "%s", fec && !fec_own ? "auto" : "");
  return 1;
}

// now_link's own word on the power and a trial, and whether a jump is under way. 0: no answer.
static int read_live(int* jump) {
  char b[6144];
  *jump = 0;
  const int got = wbn_http_get(&live, "/live", b, sizeof b) > 0;
  S.txpwr_qdb = got ? set_json_int(b, "txq") : kSetUnknown;
  S.trial = got ? set_json_int(b, "txt") : kSetUnknown;
  S.txpwr_max = got ? set_json_int(b, "txm") : kSetUnknown;
  const char* jp = got ? set_json(b, "jp") : NULL;
  *jump = jp && strncmp(jp, "\"idle", 5) != 0;
  return S.txpwr_qdb != kSetUnknown;
}

static void read_venc(void) {
  char b[2048];
  S.rec = wbn_http_get(&venc, "/api/v1/record/status", b, sizeof b) ? set_json_int(b, "active") : kSetUnknown;
  if (!fec_own) return;
  const int on = wbn_http_get(&venc, "/api/v1/get?outgoing.fec", b, sizeof b) ? set_json_int(b, "value") : kSetUnknown;
  snprintf(S.fec, sizeof S.fec, "%s", on == kSetUnknown ? "" : on ? "on" : "off");
}

// Changes when a conf or the mounts do: the page, a card.
static uint64_t outside(void) {
  static const char* const kConfs[] = {"now_link.conf", "wbn_venc.conf"};
  uint64_t h = 14695981039346656037u;
  char b[4096];
  for (int i = 0; i < 2; i++) {
    struct stat st;
    snprintf(b, sizeof b, "%s/%s", etc, kConfs[i]);
    if (!stat(b, &st)) h = (h ^ (uint64_t)st.st_mtim.tv_sec ^ (uint64_t)st.st_mtim.tv_nsec ^ (uint64_t)st.st_ino << 32) * 1099511628211u;
  }
  const int fd = open("/proc/mounts", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return h;
  for (ssize_t n; (n = read(fd, b, sizeof b)) > 0;)
    for (ssize_t i = 0; i < n; i++) h = (h ^ (uint8_t)b[i]) * 1099511628211u;
  close(fd);
  return h;
}

int main(int argc, char** argv) {
  const char *in_name = NOW_SET_SOCKET, *out_name = NOW_SETTINGS_SOCKET, *live_arg = "127.0.0.1:8093", *venc_arg = "127.0.0.1:80";
  for (int i = 1; i < argc; i += 2) {
    const char* v = i + 1 < argc ? argv[i + 1] : NULL;
    if (v && !strcmp(argv[i], "--in")) in_name = v;
    else if (v && !strcmp(argv[i], "--out")) out_name = v;
    else if (v && !strcmp(argv[i], "--live")) live_arg = v;
    else if (v && !strcmp(argv[i], "--venc")) venc_arg = v;
    else if (v && !strcmp(argv[i], "--cgi")) cgi = v;
    else if (v && !strcmp(argv[i], "--etc")) etc = v;
    else {
      fprintf(stderr, "usage: wbn_set [--in @NAME] [--out @NAME] [--live ADDR:PORT] [--venc ADDR:PORT] [--cgi FILE] [--etc DIR]\n"
                      "  the camera's settings from the ground, over now_link (D51); no option is needed\n");
      return 2;
    }
  }
  struct sockaddr_un ia, oa;
  socklen_t il, ol;
  if (un_addr(in_name, &ia, &il) || un_addr(out_name, &oa, &ol) || wbn_inet_parse(live_arg, &live) || wbn_inet_parse(venc_arg, &venc)) return 2;
  sigset_t wait_mask;
  wbn_signals(&wait_mask);
  const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd < 0 || bind(fd, (const struct sockaddr*)&ia, il) < 0) {
    fprintf(stderr, "wbn_set: %s: %s\n", in_name, strerror(errno));
    return 1;
  }
  set_state_init(&S);
  int refresh = 1, known = 0;         // ask the CGI what is set; it has said so once
  int trial_req = 0, trial_qdb = 0;   // the request that put a power on trial, and the power; 0: none
  int done = 0, trial_over = 0;       // requests answered once the values are read again: done, or a trial that ended
  uint64_t next = 0, seen = outside();
  char held[80] = "";  // a SET waiting for the CGI's GET to end
  int held_n = 0;
  while (!wbn_stop) {
    int say = 0;
    if (C.pid && cgi_poll()) {
      int j;
      if (!C.post) {
        const int got = take_state();
        if (got) known = 1;
        else {  // not known, and asked again on the next tick
          S.txpwr_saved = S.txpwr_auto = S.card = S.rec_boot = kSetUnknown;
          S.fec[0] = 0, fec_own = 0, seen = 0;
          next = wbn_now_us() + kTickUs;
        }
        read_live(&j), read_venc();
        if (!refresh) {  // else the values are older than the request: the next GET
          if (done) answer(done, "ok", "");
          else if (trial_over) answer(trial_over, (got ? S.txpwr_saved : S.txpwr_qdb) == trial_qdb ? "ok" : "back", "");  // ok: the page saved it
          trial_over = 0;
          done = 0;
        }
      } else {
        const int ok = strstr(C.out, "\"ok\":true") != NULL;
        usleep(100000);  // now_link renews /live every 50 ms or so: not the one from before the request
        read_live(&j);
        if (!ok) {
          const char* m = set_json(C.out, "msg");
          fprintf(stderr, "wbn_set: request %d refused: %.200s\n", C.req, m ? m : "(no answer)");
          answer(C.req, "refused", !C.out[0] ? "timeout" : strstr(C.out, "no SD card") ? "no_card" : strstr(C.out, "over the camera's limit") ? "limit" : "failed");
        } else if (C.kind == kSetTry) {
          trial_req = C.req, trial_qdb = C.qdb;
          answer(C.req, "trying", "");
        } else {
          done = C.req;
          if (C.kind == kSetKeep) S.txpwr_auto = 0;  // at once: the conf is read again later
        }
        if (C.kind != kSetTry && S.trial == kSetUnknown) trial_req = 0;  // over: a keep's answer, or auto's, stands
        refresh = !ok || C.kind != kSetTry || S.rec_boot == kSetUnknown;  // a trial saves nothing, but a failed GET is still owed
        seen = outside();  // our own write
        next = wbn_now_us() + kSoonUs;
      }
      say = 1;
    }
    const uint64_t now = wbn_now_us();
    if (now >= next && !C.pid) {
      int j;
      if (read_live(&j) && trial_req && S.trial == kSetUnknown) trial_over = trial_req, trial_req = 0, refresh = 1;
      read_venc();
      const uint64_t o = outside();
      if (o != seen) seen = o, refresh = 1;
      next = now + (trial_req ? kSoonUs : kTickUs);
      say = 1;
    }
    uint8_t b[80];
    for (ssize_t n; (n = recv(fd, b, sizeof b - 1, 0)) >= 0;) {
      if (n < 2) continue;
      b[n] = 0;
      if ((C.pid && C.post) || held_n || done) answer(b[0], "refused", "busy"), say = 1;
      else held_n = b[0], memcpy(held, b + 1, (size_t)n);
    }
    if (held_n && !C.pid && !done) {
      char form[96];
      int qdb = 0, j;
      const set_kind k = set_form(held, form, sizeof form, &qdb);
      const int n = held_n;
      held_n = trial_over = 0;  // an ended trial's answer would hide this one's
      read_live(&j);
      if (k == kSetBad) answer(n, "refused", "bad");
      else if (j) answer(n, "refused", "moving");
      else if (k == kSetOther && S.trial != kSetUnknown && strcmp(held, "txpwr_qdb=auto")) answer(n, "refused", "trial");  // it could hide what the new power does
      else if (k == kSetKeep && S.trial != qdb) answer(n, "refused", "no_trial");
      else if (cgi_start(form, k, qdb, n)) answer(n, "refused", "failed");
      else answer(n, "applying", "");
      say = 1;
    }
    if (refresh && !C.pid && !cgi_start(NULL, kSetBad, 0, 0)) refresh = 0;
    if (say && known) {
      char r[256];
      const size_t n = set_report(&S, r, sizeof r);
      if (n) sendto(fd, r, n, MSG_DONTWAIT, (const struct sockaddr*)&oa, ol);  // no now_link: nobody to tell
    }
    struct pollfd p[2] = {{fd, POLLIN, 0}, {C.fd, POLLIN, 0}};
    const uint64_t t = wbn_now_us(), until = C.pid ? t + 100000 : next;
    const uint64_t wait = until > t ? until - t : 0;
    const struct timespec ts = {(time_t)(wait / 1000000u), (long)(wait % 1000000u) * 1000};
    if (ppoll(p, 2, &ts, &wait_mask) < 0 && errno != EINTR) return fprintf(stderr, "wbn_set: ppoll: %s\n", strerror(errno)), 1;
    wbn_stop_pending();
  }
  return 0;
}
