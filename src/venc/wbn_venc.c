// SPDX-License-Identifier: GPL-2.0-only
// wbn_venc: the camera's venc adaptor (ARCHITECTURE D4, D40). The capacity
// statement in (docs/WIRE.md §9), venc's API out, over its control socket or
// HTTP (venc_get); what it wants venc set to is venc_rule.h. It is outside
// the link (D3, D8).
//
// - It acts only while statements come (now_link runs): none yet, or none
//   for kStaleUs, and venc is left alone.
// - It reads the fields back before a write and every kCheckUs, and writes
//   only those that differ, through /api/v1/live/set (applied at once, never
//   saved). A restarted venc is put right, and a value venc has is not
//   written again (a bitrate write is an IDR on Star6E).
// - The range mode's and auto's frame rate (D44, D46: 50, or 60 in AUTO
//   60; venc_rule_hold_fps) is a sensor mode, pinned through
//   /api/v1/set: a venc restart, and saved with the live fields, so only
//   once those are in place. venc's own sensor.mode (-1: venc picks) is kept
//   in <state>/venc_mode before the pin and put back after the mode, from
//   any start; outside that, the sensor mode is never touched. On a mode
//   whose rate is a range (Star6E), video0.fps is set to that rate live after
//   the mode, venc's own kept in <state>/venc_fps and put back before any
//   sensor-mode set (a persisting set saves venc's running config). A 50
//   that a set from elsewhere saved, which venc then picked its mode from,
//   is saved back to venc's own rate and venc restarted (venc_saved_fps).
// - AUTO 60 (mode 4) holds 60 the same way, with the datagram that cuts a
//   60 fps frame into 6 (venc_rule_payload), and sets venc's FEC parity to
//   33 % (venc_rule_fec_pct): venc's own outgoing.fecPercent kept in
//   <state>/venc_fec_pct before and put back once AUTO 60 ends, in the
//   same live write as the datagram it sizes. A switch between the two
//   autos moves the hold, a sensor-mode pin (a venc restart): on CV610
//   between modes 6 and 1; on Star6E, whose mode 3 (top 100) holds 50 but
//   not 60 evenly, AUTO 60 pins the IMX335's mode 1 (2560x1920, top 60) and
//   the 50 hold puts venc's own mode back first (venc_hold_mode). venc's
//   own values stay kept until auto ends.
// - In the range mode and auto the datagram follows venc's FEC parity
//   percent (venc_rule.h, venc_frame_payload), read from venc: a change
//   there is followed at the next read-back.
// - A venc that does not answer is asked again every kRetryUs; a write it
//   refuses waits for the next read-back, and is logged once.
// - The watchdog (venc_rule.h, venc_watch): a venc that died is started
//   again with its init script, its log's tail kept in <log>.died before
//   the first start of a run (the start empties the log). The start runs
//   beside the loop and is reaped by it; its output goes to stderr.
#define _GNU_SOURCE  // ppoll
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "now/statement.h"
#include "venc_rule.h"
#include "wbn_sys.h"

#define kCheckUs 10000000u
#define kRetryUs 1000000u
#define kStaleUs 1000000u  // ten statements missed (WIRE §9: one every 100 ms)

// venc's files, the same on every backend but the log's place. Under
// --root in the tests.
static const char* root = "";
#define kVencInit "/etc/init.d/S95waybeam"
#define kVencPidfile "/var/run/waybeam.pid"  // the CV610's start only, so far
#define kVencCtl "/var/run/waybeam.ctl"     // venc's control socket, if its system.ctlSocket says so
static const char* const kVencLogs[] = {"/var/run/waybeam.log" /* CV610 */, "/tmp/waybeam.log" /* Star6E, Maruko */};

static const char* rooted(const char* path, char* b, size_t cap) {
  return (size_t)snprintf(b, cap, "%s%s", root, path) < cap ? b : "";
}

// GET `path` from venc, as wbn_http_get, over its control socket when venc has
// it there (venc's HTTP_API_CONTRACT.md, "Control Socket Transport"; the answer
// is "<status> <json>"): no waiting behind a client on port 80 that is slow
// to send its request. Only a socket nobody serves falls back to HTTP: a
// request sent may have run. A socket per request, so a late answer has
// nowhere to go.
static size_t venc_get(const struct sockaddr_in* http, const char* path, char* b, size_t cap) {
  static int last = -1;  // the transport of the last answer
  struct sockaddr_un un = {.sun_family = AF_UNIX};
  const struct timeval tv = {0, 500000};
  const int s = rooted(kVencCtl, un.sun_path, sizeof un.sun_path)[0] ? socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0) : -1;
  // The bind is an autobind: venc answers only a socket with an address.
  const int ctl = s >= 0 && !bind(s, (const struct sockaddr*)&un, sizeof un.sun_family) &&
                  !connect(s, (const struct sockaddr*)&un, sizeof un);
  ssize_t n = -1;
  if (ctl) {
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    if (send(s, path, strlen(path), 0) >= 0) n = recv(s, b, cap - 1, 0);
  }
  if (s >= 0) close(s);
  if (!ctl) n = (ssize_t)wbn_http_get(http, path, b, cap);
  if (n < 0) n = 0;
  b[n] = 0;
  if (n && ctl != last) fprintf(stderr, "wbn_venc: venc over %s\n", ctl ? "its control socket" : "HTTP"), last = ctl;
  return (size_t)n;
}

// The value in venc's answer to /api/v1/get?FIELD, `{"ok":true,"data":
// {"field":"...","value":V}}`, into *out: a number, or true/false as 1/0.
// 1: a value; 0: venc does not have the field (`not_found`); -1: no
// answer, or any other refusal (venc answers `paused` while it restarts).
static int venc_value(const struct sockaddr_in* venc, const char* field, long* out) {
  char path[96], b[512];
  snprintf(path, sizeof path, "/api/v1/get?%s", field);
  if (!venc_get(venc, path, b, sizeof b)) return -1;
  if (strstr(b, "\"ok\":false")) return strstr(b, "\"not_found\"") ? 0 : -1;
  const char* v = strstr(b, "\"ok\":true") ? strstr(b, "\"value\":") : NULL;
  if (!v) return -1;
  v += 8;
  if (!strncmp(v, "true", 4)) return *out = 1, 1;
  if (!strncmp(v, "false", 5)) return *out = 0, 1;
  char* end;
  *out = strtol(v, &end, 10);
  return end != v ? 1 : -1;
}

static int refusing;  // a refusal has been logged since venc last had it all
static venc_watch watch;

// One `api` ("/api/v1/live/set", "/api/v1/set") of `set` ("a=1&b=2").
// 1: taken; 0: refused; -1: no answer.
static int venc_set(const struct sockaddr_in* venc, const char* api, const char* set) {
  char q[160], b[512];
  snprintf(q, sizeof q, "%s?%s", api, set);
  if (strcmp(api, "/api/v1/live/set")) watch.asked_us = wbn_now_us();  // a set or restart restarts venc, which may drop its answer
  if (!venc_get(venc, q, b, sizeof b)) return -1;
  if (strstr(b, "\"ok\":true")) {
    printf("{\"ev\":\"set\",\"q\":\"%s\"}\n", set);
    fflush(stdout);
    return 1;
  }
  const char* body = strstr(b, "\r\n\r\n");  // HTTP's headers; none over the socket
  if (!refusing) fprintf(stderr, "wbn_venc: venc refused %s: %.200s\n", set, body ? body + 4 : b);
  refusing = 1;
  return 0;
}

static const char* state_dir = NOW_STATE_DIR;
static char mode_file[256];  // <state>/venc_mode: venc's sensor.mode from before the range mode's pin
static char fps_file[256];   // <state>/venc_fps: venc's video0.fps from before the range mode's or auto's hold (Star6E)
static char pct_file[256];   // <state>/venc_fec_pct: venc's outgoing.fecPercent from before AUTO 60's

// The value kept in `file`; 0: none.
static int kept_value(const char* file, long* v) {
  FILE* f = fopen(file, "r");
  if (!f) return 0;
  const int ok = fscanf(f, "%ld", v) == 1;
  fclose(f);
  return ok;
}

static int keep_value(const char* file, long v) {
  char tmp[sizeof mode_file + 4];
  snprintf(tmp, sizeof tmp, "%s.new", file);
  FILE* f = fopen(tmp, "w");
  if (!f) return 0;
  const int ok = fprintf(f, "%ld\n", v) > 0 && fflush(f) == 0 && fsync(fileno(f)) == 0;
  if (fclose(f) != 0 || !ok || rename(tmp, file) != 0) return 0;
  const int d = open(state_dir, O_RDONLY | O_DIRECTORY);  // the rename too, as src/state.cpp
  const int synced = d >= 0 && fsync(d) == 0;
  if (d >= 0) close(d);
  return synced;
}

// D44 on Star6E: in the range mode and auto, video0.fps at `fps` while venc
// runs `run`, a sensor mode venc_fps_held() takes; venc's own kept first.
// With run NULL, the kept one put back. Both live: venc does not save a
// live set, but a persisting /api/v1/set saves its whole running config, so
// the kept rate goes back before any (venc_hold_mode). Answers as
// venc_hold_mode.
static int venc_hold_fps(const struct sockaddr_in* venc, const venc_mode* run, int want) {
  static int no_file;  // logged since last fine
  long fps, kept;
  const int has = kept_value(fps_file, &kept);
  if (run ? !venc_fps_held(run, want) : !has) return 1;  // a fixed rate (CV610): not even read
  if (venc_value(venc, "video0.fps", &fps) <= 0) return -1;
  char q[32];
  if (!run) {
    snprintf(q, sizeof q, "video0.fps=%ld", kept);
    const int ok = fps == kept ? 1 : venc_set(venc, "/api/v1/live/set", q);
    if (ok == 1) unlink(fps_file);
    return ok;
  }
  if (fps == want) return 1;
  if (!has && !keep_value(fps_file, fps)) {  // no rate it could not undo
    if (!no_file) fprintf(stderr, "wbn_venc: %s: %s: the frame rate is left as it is\n", fps_file, strerror(errno));
    no_file = 1;
    return 1;
  }
  no_file = 0;
  snprintf(q, sizeof q, "video0.fps=%d", want);
  return venc_set(venc, "/api/v1/live/set", q);
}

// Before a persisting /api/v1/set: venc saves its whole running config, so
// AUTO 60's live parity goes back to venc's own first, as the fps hold does
// (venc_hold_fps). The kept file stays; the next sync sets 33 % again. 1:
// venc has its own (or there is none kept); 0: refused; -1: no answer.
static int venc_unhold_pct(const struct sockaddr_in* venc) {
  long kept, cur;
  char q[48];
  if (!kept_value(pct_file, &kept)) return 1;
  const int got = venc_value(venc, "outgoing.fec_percent", &cur);
  if (got <= 0) return got < 0 ? -1 : 1;
  if (cur == kept) return 1;
  snprintf(q, sizeof q, "outgoing.fec_percent=%ld", kept);
  return venc_set(venc, "/api/v1/live/set", q);
}

// D44 on Star6E: a 50 a set from elsewhere saved (venc's WebUI; a persisting
// set saves venc's running config, our live 50 included), which venc's next
// start picked its mode from (the IMX335: mode 1, 3..60, no divisor of it).
// Called with venc picking (sensor.mode -1) and its own rate `kept`, so its
// own pick was held: on a running mode venc_fps_held() does not take at 50,
// venc's own rate saved back (video0.fps, live: no restart) and venc
// restarted to pick again. Until venc answers the restart it stays owed,
// and for kVencSettleUs after, its running mode may be the old one, so it
// is waited out, not pinned. kVencGoOn: not that; else venc_hold_mode's
// answer.
enum { kVencGoOn = 2, kVencSettleUs = 5000000 };
static int restart_owed;          // venc's own rate saved back, the restart not answered
static uint64_t settle_until_us;  // after that restart: venc's running mode not trusted before

static int venc_saved_fps(const struct sockaddr_in* venc, const venc_mode* m, size_t n, int running, long kept) {
  const venc_mode* run = NULL;
  for (size_t i = 0; i < n; i++)
    if (m[i].index == running) run = &m[i];
  if (run && venc_fps_held(run, kVencRangeFps)) return restart_owed = 0, settle_until_us = 0, kVencGoOn;
  if (wbn_now_us() < settle_until_us) return 1;
  if (!run) return kVencGoOn;  // mid-restart: no mode to go by
  if (!restart_owed) {
    long fps;
    char q[32];
    if (venc_value(venc, "video0.fps", &fps) <= 0) return -1;
    if (fps != kVencRangeFps) return kVencGoOn;  // venc's own pick at its own rate: the pin's case
    snprintf(q, sizeof q, "video0.fps=%ld", kept);
    int ok = venc_unhold_pct(venc);
    if (ok == 1) ok = venc_set(venc, "/api/v1/set", q);
    if (ok != 1) return ok;
    restart_owed = 1;
    fprintf(stderr, "wbn_venc: venc picked mode %d from a saved %d fps: its own %ld saved back, restarting it\n",
            running, kVencRangeFps, kept);
  }
  const int ok = venc_set(venc, "/api/v1/restart", "");
  if (ok == 1) restart_owed = 0, settle_until_us = wbn_now_us() + kVencSettleUs;
  return ok;
}

// D44, D46: in the range mode and auto, the sensor mode that holds their
// rate (venc_rule_hold_fps: 50, or 60 in AUTO 60), pinned when venc runs
// another, then its frame rate (venc_hold_fps); outside
// it, the kept video0.fps and then sensor.mode put back. The mode is checked
// against venc's configured sensor.mode, which a pin sets at once, not its
// running one, which lags through the restart. 1: venc has it, or there is
// nothing to do (no mode for the rate, logged once); 0: refused; -1: no
// answer.
static int venc_hold_mode(const struct sockaddr_in* venc, const venc_rule* r) {
  static int no_mode, no_file;  // logged since last fine
  long conf = -1, kept, kept_fps;
  const int hold = venc_rule_hold_fps(r), range = hold > 0, has = kept_value(mode_file, &kept);
  const int has_fps = kept_value(fps_file, &kept_fps) && kept_fps != kVencRangeFps;
  char q[32];
  static char b[16384];  // one thread; off the stack
  venc_mode m[16];
  int running = -1;
  size_t n = 0;
  if ((range || has || has_fps) && venc_value(venc, "sensor.mode", &conf) <= 0) return -1;
  const int saved_50 = conf < 0 && has_fps;  // a saved 50 can only be venc's own pick's (venc_saved_fps)
  if (!saved_50) restart_owed = 0;
  if (range || saved_50) {
    if (!venc_get(venc, "/api/v1/modes", b, sizeof b) || !strstr(b, "\"ok\":true")) return -1;
    n = venc_parse_modes(b, m, sizeof m / sizeof *m, &running);
    const int ok = saved_50 ? venc_saved_fps(venc, m, n, running, kept_fps) : kVencGoOn;
    if (ok != kVencGoOn) return ok;
  }
  if (range && !n) return 1;  // no mode list to judge by: leave venc as it is, a pin too
  // venc's running mode lags a pin; its configured one does not.
  const int from = conf >= 0 ? (int)conf : running;
  const int any_size = hold == kVencAuto60Fps || hold == kVenc10mhzFps;  // D46: AUTO 60 and the 10 MHz mode may move to another capture size
  const int want = range ? venc_pick_mode(m, n, from, hold, any_size) : -1;
  // Put back, the rate first; venc saves a set before it answers, so the file's work is then done. Also
  // a pin of another capture size (AUTO 60 on Star6E) that the 50 fps hold has no mode beside: venc's
  // own first, and the hold is picked from it at the next sync. (A pin whose capture size does have a
  // 50 fps mode keeps that size: venc's own pick is not known while a pin stands. No sensor table in
  // use has one: the IMX335 has none at 2560x1920, the IMX662's modes are one size.)
  if (!range || (want < 0 && has && conf != kept)) {
    int ok = venc_hold_fps(venc, NULL, 0);
    if (ok != 1 || !has) return ok;
    snprintf(q, sizeof q, "sensor.mode=%ld", kept);
    if (conf != kept && (ok = venc_unhold_pct(venc)) == 1) ok = venc_set(venc, "/api/v1/set", q);
    if (ok == 1) unlink(mode_file);
    return ok;
  }
  if (want < 0 && !no_mode) fprintf(stderr, "wbn_venc: venc has no sensor mode for %d fps beside mode %d: left as it is\n", hold, from);
  no_mode = want < 0;
  if (want < 0) return venc_hold_fps(venc, NULL, 0);  // venc's own stands: not the other auto's live rate either
  const venc_mode* run = NULL;
  for (size_t i = 0; i < n; i++)
    if (m[i].index == want) run = &m[i];
  // The mode in place: its frame rate. Pinned, or venc's own pick of a mode
  // whose rate is a range (Star6E): no pin, so no restart; venc picks from
  // its saved fps, which a live set leaves. Not a fixed rate (CV610): venc
  // reports its old mode for a while after a set, so only a pin holds.
  if (conf == want || (conf < 0 && want == running && run && venc_fps_held(run, hold))) return run ? venc_hold_fps(venc, run, hold) : 1;
  int ok = venc_hold_fps(venc, NULL, 0);  // a pin saves venc's running config: venc's own rate in it, not a live hold
  if (ok != 1) return ok;
  if (!has && !keep_value(mode_file, conf)) {  // no pin it could not undo
    if (!no_file) fprintf(stderr, "wbn_venc: %s: %s: the sensor mode is left as it is\n", mode_file, strerror(errno));
    no_file = 1;
    return 1;
  }
  no_file = 0;
  if ((ok = venc_unhold_pct(venc)) != 1) return ok;  // a pin saves venc's running config: venc's own parity in it
  snprintf(q, sizeof q, "sensor.mode=%d", want);
  return venc_set(venc, "/api/v1/set", q);
}

// Reads what venc has and writes what differs from the rule: the payload size
// and bitrate in one write, FEC in its own (venc checks a write as a whole,
// so a refused FEC must not hold back the bitrate), then the sensor mode
// once venc has the rest (D44). 1: venc has it all; 0: it refused a write;
// -1: it did not answer (a failed read ends it).
static int venc_sync(const struct sockaddr_in* venc, const venc_rule* r) {
  char q[128] = "";
  size_t n = 0;
  long bitrate = 0, fec = 0, payload, pct = 0;
  if (r->bitrate_kbps && venc_value(venc, "video0.bitrate", &bitrate) <= 0) return -1;
  if (venc_value(venc, "outgoing.max_payload_size", &payload) <= 0) return -1;
  // AUTO 60's parity (D46, 2026-12-15): venc's own kept first, and put back
  // once AUTO 60 ends. A venc without the field is left alone. Its own
  // write, ahead of the read-back below, so the datagram is sized for the
  // percent in force and a refused percent holds back no bitrate.
  int ok = 1;
  static int no_pct_file;  // logged since last fine
  long cur_pct = 0, kept_pct = 0, set_pct = 0;
  const int want_pct = venc_rule_fec_pct(r), has_pct = kept_value(pct_file, &kept_pct);
  if (want_pct || has_pct) {
    const int got = venc_value(venc, "outgoing.fec_percent", &cur_pct);
    if (got < 0) return -1;
    const long target = want_pct ? want_pct : kept_pct;
    if (!got || cur_pct == target) {
      if (!want_pct) unlink(pct_file);
    } else if (want_pct && !has_pct && !keep_value(pct_file, cur_pct)) {  // no percent it could not undo
      if (!no_pct_file) fprintf(stderr, "wbn_venc: %s: %s: the FEC parity is left as it is\n", pct_file, strerror(errno));
      no_pct_file = 1;
    } else {
      no_pct_file = 0;
      set_pct = target;
    }
  }
  if (set_pct) {
    char pq[48];
    snprintf(pq, sizeof pq, "outgoing.fec_percent=%ld", set_pct);
    if ((ok = venc_set(venc, "/api/v1/live/set", pq)) < 0) return -1;
    if (ok == 1 && !want_pct) unlink(pct_file);  // venc's own is back
  }
  // The range mode's and auto's datagram follows venc's parity (D44, D46):
  // the percent once FEC is on, the one this sync leaves (venc's own when
  // not following the link); a venc before outgoing.fecPercent sends
  // kVencFecPctDefault.
  if (venc_rule_range(r)) {
    if (r->fec < 0 && venc_value(venc, "outgoing.fec", &fec) <= 0) return -1;
    // A venc without the field gets 25 %; no answer is not that (try again).
    const int got = (r->fec >= 0 ? r->fec : fec) ? venc_value(venc, "outgoing.fec_percent", &pct) : 1;
    if (got < 0) return -1;
    if (!got) pct = kVencFecPctDefault;
  }
  const int want_payload = venc_rule_payload(r, (unsigned)pct);
  // The payload first: venc applies one write's fields in the order given,
  // and works the encoder's share of a bitrate out from the payload size in
  // force when the bitrate lands.
  if (payload != want_payload)
    n += (size_t)snprintf(q + n, sizeof q - n, "outgoing.max_payload_size=%d&", want_payload);
  if ((uint32_t)bitrate != r->bitrate_kbps)
    n += (size_t)snprintf(q + n, sizeof q - n, "video0.bitrate=%" PRIu32 "&", r->bitrate_kbps);
  if (n) q[n - 1] = 0;  // the last '&'
  const int w = n ? venc_set(venc, "/api/v1/live/set", q) : 1;
  if (w < ok) ok = w;
  if (ok >= 0 && r->fec >= 0) {
    if (venc_value(venc, "outgoing.fec", &fec) <= 0) return -1;
    if (fec != r->fec) {
      const int f = venc_set(venc, "/api/v1/live/set", r->fec ? "outgoing.fec=true" : "outgoing.fec=false");
      if (f < ok) ok = f;
    }
  }
  if (ok == 1 && (ok = venc_hold_mode(venc, r)) < 0) return -1;
  if (ok == 1) refusing = 0;
  return ok;
}

// A venc process: the daemon, or either side of its restart (venc's names).
static int venc_running(void) {
  char proc[256];
  DIR* d = opendir(rooted("/proc", proc, sizeof proc));
  if (!d) return 1;  // cannot tell: never start a second one
  int found = 0;
  for (struct dirent* e; !found && (e = readdir(d));) {
    if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
    char path[520], comm[32] = "";
    snprintf(path, sizeof path, "%s/%s/comm", proc, e->d_name);
    FILE* f = fopen(path, "r");
    if (!f) continue;  // gone meanwhile
    if (fgets(comm, sizeof comm, f))
      found = !strcmp(comm, "waybeam\n") || !strcmp(comm, "waybeam-resp\n") || !strcmp(comm, "waybeam-wd\n");
    fclose(f);
  }
  closedir(d);
  return found;
}

// The last 64 KB of each venc log there is, into <log>.died.
static void keep_logs(void) {
  for (size_t i = 0; i < sizeof kVencLogs / sizeof *kVencLogs; i++) {
    char src[256], dst[264];
    rooted(kVencLogs[i], src, sizeof src);
    const int in = open(src, O_RDONLY | O_CLOEXEC);
    if (in < 0) continue;
    snprintf(dst, sizeof dst, "%s.died", src);
    const int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    const off_t end = lseek(in, 0, SEEK_END);
    if (out >= 0 && end >= 0 && lseek(in, end > 65536 ? end - 65536 : 0, SEEK_SET) >= 0) {
      char b[4096];
      for (ssize_t n; (n = read(in, b, sizeof b)) > 0;)
        if (write(out, b, (size_t)n) != n) break;
    }
    if (out >= 0) close(out);
    close(in);
  }
}

// Starts venc with its init script, without waiting for it; the dead venc's
// log first, on the first start of a run (later ones would keep a failed
// start's). The pid, or -1.
static pid_t venc_start(int first) {
  char init[256];
  rooted(kVencInit, init, sizeof init);
  const pid_t p = fork();
  if (p == 0) {  // venc must not inherit wbn_venc's blocked signals, its ignored SIGPIPE or its session
    if (first) keep_logs();  // here, off the loop
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    signal(SIGPIPE, SIG_DFL);
    setsid();
    const int null = open("/dev/null", O_RDONLY);
    if (null > STDIN_FILENO) dup2(null, STDIN_FILENO), close(null);
    dup2(STDERR_FILENO, STDOUT_FILENO);  // stdout is the counters; the script's lines go to the log
    execl(init, init, "start", (char*)NULL);
    fprintf(stderr, "wbn_venc: %s: %s\n", init, strerror(errno));
    _exit(127);
  }
  if (p < 0) fprintf(stderr, "wbn_venc: fork: %s\n", strerror(errno));
  return p;
}

static void usage(void) {
  fprintf(stderr,
          "usage: wbn_venc [--fec-auto [--fec-hold-s N]] [--statement @NAME] [--venc ADDR:PORT] [--state DIR]\n"
          "  --fec-auto         venc's FEC follows the link: on while it is down, off once it has been up\n"
          "                     without a break for --fec-hold-s (default: FEC is left as venc has it)\n"
          "  --fec-hold-s N     that hold-off, 1..3600 s (default 10)\n"
          "  --statement @NAME  the abstract socket now_link sends its statement to (default " NOW_STATEMENT_SOCKET ")\n"
          "  --venc ADDR:PORT   venc's HTTP API (default 127.0.0.1:80), used while\n"
          "                     " kVencCtl " is not there\n"
          "  --state DIR        where venc's sensor mode and frame rate are kept through the range mode (default " NOW_STATE_DIR ")\n"
          "  --root DIR         (tests) look for venc's init script, pidfile, socket, logs and process under DIR\n");
}

int main(int argc, char** argv) {
  const char *name = NOW_STATEMENT_SOCKET, *venc_arg = "127.0.0.1:80";
  int fec_auto = 0, hold_given = 0;
  char* end;
  unsigned fec_hold_s = kVencFecHoldS;
  for (int i = 1; i < argc; i++) {
    const char* a = argv[i];
    if (!strcmp(a, "--fec-auto")) {
      fec_auto = 1;
      continue;
    }
    if (i + 1 >= argc) return usage(), 2;
    if (!strcmp(a, "--fec-hold-s")) {
      const unsigned long v = strtoul(argv[++i], &end, 10);
      if (*end || !v || v > 3600) return usage(), 2;
      fec_hold_s = (unsigned)v;
      hold_given = 1;
    }
    else if (!strcmp(a, "--statement")) name = argv[++i];
    else if (!strcmp(a, "--venc")) venc_arg = argv[++i];
    else if (!strcmp(a, "--state")) state_dir = argv[++i];
    else if (!strcmp(a, "--root")) root = argv[++i];
    else return usage(), 2;
  }
  struct sockaddr_in venc;
  if (wbn_inet_parse(venc_arg, &venc)) return usage(), 2;
  struct sockaddr_un un;
  const size_t nl = strlen(name);
  if (name[0] != '@' || nl < 2 || nl >= sizeof un.sun_path || (hold_given && !fec_auto) ||
      (size_t)snprintf(mode_file, sizeof mode_file, "%s/venc_mode", state_dir) >= sizeof mode_file ||
      (size_t)snprintf(fps_file, sizeof fps_file, "%s/venc_fps", state_dir) >= sizeof fps_file ||
      (size_t)snprintf(pct_file, sizeof pct_file, "%s/venc_fec_pct", state_dir) >= sizeof pct_file)
    return usage(), 2;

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
  venc_rule_init(&r, fec_auto, fec_hold_s);
  printf("{\"ev\":\"up\",\"statement\":\"%s\",\"venc\":\"%s\",\"fec_auto\":%s,\"fec_hold_s\":%u}\n", name, venc_arg,
         fec_auto ? "true" : "false", fec_hold_s);
  fflush(stdout);

  uint64_t next = 0;  // when venc is next read back; 0: at once
  uint64_t last = 0;  // the last statement
  int heard = 0;      // a statement within kStaleUs: now_link runs
  int answered = 1;   // the last read-back reached venc: one log line per outage
  pid_t starting = 0; // the watchdog's venc start, until reaped
  while (!wbn_stop) {
    int status;
    const pid_t reaped = starting > 0 ? waitpid(starting, &status, WNOHANG) : 0;
    if (reaped > 0)
      fprintf(stderr, "wbn_venc: %s start ended: %s %d\n", kVencInit, WIFEXITED(status) ? "exit" : "signal",
              WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status));
    if (reaped > 0 || (reaped < 0 && errno == ECHILD)) starting = 0;  // ECHILD: reaped elsewhere
    const uint64_t now = wbn_now_us();
    if (heard && now - last >= kStaleUs) {
      heard = 0;
      watch.gone_us = 0;  // no looks meanwhile: the 5 s starts over
      fprintf(stderr, "wbn_venc: no statement for %u ms: venc left alone\n", kStaleUs / 1000);
    }
    if (heard && now >= next) {
      const int ok = venc_sync(&venc, &r);
      if ((ok >= 0) != answered) fprintf(stderr, "wbn_venc: venc %s\n", ok >= 0 ? "answers again" : "does not answer");
      answered = ok >= 0;
      char path[256];
      const int pidfile = !access(rooted(kVencPidfile, path, sizeof path), F_OK);
      watch.pidfile_seen |= pidfile;
      if (ok >= 0) watch.gone_us = 0, watch.starts = 0;
      else if (starting <= 0 && venc_watch_tick(&watch, pidfile, wbn_now_us(), venc_running)) {
        fprintf(stderr, "wbn_venc: no venc process for %d s: starting it (%s; start %d of %d until venc answers)\n",
                kVencGoneS, pidfile ? "its pidfile is there" : "it was asked to restart", watch.starts, kVencStartsMax);
        printf("{\"ev\":\"venc_start\"}\n");
        fflush(stdout);
        starting = venc_start(watch.starts == 1);
      }
      // From the sync's end: a venc that hangs is not asked back to back. Soon
      // after a set or restart of ours, again in kRetryUs: venc restarts from
      // its saved config, without the live values (AUTO 60's parity) to put back.
      const uint64_t done = wbn_now_us();
      next = done + (ok < 0 || (watch.asked_us && done - watch.asked_us < kCheckUs) ? kRetryUs : kCheckUs);
    }
    struct pollfd p = {fd, POLLIN, 0};
    const uint64_t t = wbn_now_us(), until = next < last + kStaleUs ? next : last + kStaleUs;
    const uint64_t wait = until > t ? until - t : 0;
    const struct timespec ts = {(time_t)(wait / 1000000u), (long)(wait % 1000000u) * 1000};
    if (ppoll(&p, 1, heard ? &ts : NULL, &wait_mask) < 0 && errno != EINTR) {  // no statement yet: no timer
      fprintf(stderr, "wbn_venc: ppoll: %s\n", strerror(errno));
      return 1;
    }
    wbn_stop_pending();
    uint8_t b[64];
    for (ssize_t n; (n = recv(fd, b, sizeof b, 0)) > 0;) {
      now_statement s;
      if (!now_statement_decode(b, (size_t)n, &s)) continue;
      last = wbn_now_us();
      if (venc_rule_statement(&r, s.link_up, s.capacity_kbps, s.mode, last) || !heard) next = 0;
      heard = 1;
    }
  }
  close(fd);
  return 0;
}
