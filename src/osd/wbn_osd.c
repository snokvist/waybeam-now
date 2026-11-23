// SPDX-License-Identifier: GPL-2.0-or-later
// wbn_osd: the flight controller's MSP DisplayPort grid on the camera's
// encoder overlay, msposd-style. MSP arrives from the FC's UART or as UDP
// datagrams (a ground relay, or tools/mspdp_sim.py); the grid is scaled to
// the encoded video (asked of venc, or --video) in whole 2:3 cells and drawn
// changed-cells-only into the overlay at --hz. One backend is linked
// per build (osd_backend.h). stdout is NDJSON, blocking: a file or
// /dev/null, never a pipe that can stall.
#define _GNU_SOURCE  // ppoll
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "lodepng.h"
#include "msp_dp.h"
#include "osd_backend.h"
#include "osd_render.h"
#include "wbn_sys.h"

enum {
  FALLBACK_K = 12,         // 24x36 cells: the window size proven on both SoCs
  REBIND_AFTER_MS = 1000,  // commits failing this long: rebuild the overlay
  VIDEO_MAX = 8192,        // a larger size from venc or --video is refused
  RETRY_MS = 1000,         // a build that failed is tried again this much later
  KEEPALIVE_MS = 3000,     // --canvas-keepalive: resend when DRAWs stall this long
  IDLE_COMMIT_MS = 1000,   // nothing changed this long: commit anyway, to learn the overlay still exists
};

// The sheet whose glyph height equals the cell's (no scaling), else the one
// with the tallest glyph (scaling down keeps detail; up only softens), each
// file read once; then decoded and converted to the cell size.
static int font_load(const char* const path[2], int cell_w, int cell_h, osd_font* out, const char** used) {
  unsigned char* b[2] = {NULL, NULL};
  size_t n[2] = {0, 0};
  int exact = -1, tall = -1;
  unsigned tall_h = 0;
  for (int i = 0; i < 2; i++) {
    if (!path[i]) continue;
    unsigned w = 0, h = 0;
    LodePNGState st;
    lodepng_state_init(&st);
    if (lodepng_load_file(&b[i], &n[i], path[i]) || lodepng_inspect(&w, &h, &st, b[i], n[i]) || !h || h % 256) {
      fprintf(stderr, "wbn_osd: %s: not a 256-glyph font sheet\n", path[i]);
    } else {
      if (h / 256 == (unsigned)cell_h && exact < 0) exact = i;
      if (h > tall_h) {
        tall = i;
        tall_h = h;
      }
    }
    lodepng_state_cleanup(&st);
  }
  const int best = exact >= 0 ? exact : tall;
  int r = -1;
  if (best >= 0) {
    unsigned char* rgba = NULL;
    unsigned w = 0, h = 0;
    const unsigned err = lodepng_decode32(&rgba, &w, &h, b[best], n[best]);
    if (err)
      fprintf(stderr, "wbn_osd: %s: %s\n", path[best], lodepng_error_text(err));
    else if (!(r = osd_font_from_rgba(out, rgba, (int)w, (int)h, cell_w, cell_h)))
      *used = path[best];
    free(rgba);
  }
  free(b[0]);
  free(b[1]);
  return r;
}

// GET path from venc into b (NUL-terminated, possibly truncated): the whole
// answer within 500 ms. The length read, 0 when venc did not answer.
static size_t venc_get(const struct sockaddr_in* venc, const char* path, char* b, size_t cap) {
  size_t n = 0;
  const int s = socket(AF_INET, SOCK_STREAM, 0);
  if (s >= 0) {
    const uint64_t until = wbn_now_us() + 500000u;
    struct timeval tv = {0, 300000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    char req[128];
    const int rl = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: localhost\r\n\r\n", path);
    if (!connect(s, (const struct sockaddr*)venc, sizeof *venc) && send(s, req, (size_t)rl, MSG_NOSIGNAL) == rl) {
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

static int size_ok(int w, int h) { return w > 0 && h > 0 && w <= VIDEO_MAX && h <= VIDEO_MAX; }

// The size venc encodes: /api/v1/modes encode_width/encode_height (what the
// encoder channel was created at, after the clamp to the sensor mode, zoom
// and framing); 0 there means not yet, a miss. Only a venc without those
// keys falls back to video0.size from /api/v1/config, which is what was
// REQUESTED and can be larger than what is encoded.
static int venc_size(const struct sockaddr_in* venc, int* w, int* h) {
  char b[16384];
  if (venc_get(venc, "/api/v1/modes", b, sizeof b)) {
    static const char kW[] = "\"encode_width\":", kH[] = "\"encode_height\":";
    const char* ew = strstr(b, kW);
    const char* eh = strstr(b, kH);
    if (ew && eh)
      return sscanf(ew + sizeof kW - 1, "%5d", w) == 1 && sscanf(eh + sizeof kH - 1, "%5d", h) == 1 && size_ok(*w, *h)
                 ? 0
                 : -1;
  }
  if (!venc_get(venc, "/api/v1/config", b, sizeof b)) return -1;
  const char* v = strstr(b, "\"video0\"");
  const char* z = v ? strstr(v, "\"size\"") : NULL;
  if (!z || !(z = strchr(z + 6, '"'))) return -1;
  // "auto" (venc's default when width/height are 0) does not parse: unknown.
  return sscanf(z + 1, "%5dx%5d", w, h) == 2 && size_ok(*w, *h) ? 0 : -1;
}

static void usage(void) {
  fprintf(stderr,
          "usage: wbn_osd (--msp-udp PORT | --msp-uart DEV) --font PNG [--font-1080 PNG]\n"
          "               [--video WxH | --venc ADDR:PORT] [--grid CxR] [--max-k N] [--hz N]\n"
          "               [--bind ADDR] [--msp-baud N] [--canvas-keepalive] [--stats-s N]\n"
          "  --msp-udp PORT     MSP DisplayPort as UDP datagrams (14653 by convention)\n"
          "  --msp-uart DEV     MSP DisplayPort from the FC's UART (--msp-baud, default 115200)\n"
          "  --font PNG         msposd font sheet (24x36 glyphs for 720p); --font-1080: 36x54\n"
          "  --video WxH        the encoded size; default: asked of venc (--venc, 127.0.0.1:80):\n"
          "                     /api/v1/modes encode_width/height, else video0.size\n"
          "  --grid CxR         the FC's canvas (default 53x20, at most 60x22)\n"
          "  --max-k N          cell at most 2N x 3N (default: fill the video)\n"
          "  --hz N             overlay commits per second at most (default 5, 4..50: blink is 2 Hz)\n"
          "  --canvas-keepalive send MSP_SET_OSD_CANVAS on the UART when DRAWs stall.\n"
          "                     Only for an FC already in HD MSP mode: Betaflight reboots\n"
          "                     to switch modes, and keeps the size for its element clamp.\n");
}

int main(int argc, char** argv) {
  const char *uart = NULL, *bind_addr = "0.0.0.0", *video = NULL, *venc_arg = "127.0.0.1:80";
  const char* font_path[2] = {NULL, NULL};  // --font, --font-1080
  unsigned udp_port = 0, baud = 115200, hz = 5, stats_s = 10;
  int cols = DP_COLS_DEFAULT, rows = DP_ROWS_DEFAULT, max_k = 0, keepalive = 0;
  for (int i = 1; i < argc; i++) {
    const char* a = argv[i];
    if (!strcmp(a, "--canvas-keepalive")) {
      keepalive = 1;
      continue;
    }
    const char* v = i + 1 < argc ? argv[++i] : NULL;
    if (!v) {
      usage();
      return 2;
    }
    if (!strcmp(a, "--msp-udp")) udp_port = (unsigned)strtoul(v, NULL, 10);
    else if (!strcmp(a, "--msp-uart")) uart = v;
    else if (!strcmp(a, "--msp-baud")) baud = (unsigned)strtoul(v, NULL, 10);
    else if (!strcmp(a, "--bind")) bind_addr = v;
    else if (!strcmp(a, "--font")) font_path[0] = v;
    else if (!strcmp(a, "--font-1080")) font_path[1] = v;
    else if (!strcmp(a, "--video")) video = v;
    else if (!strcmp(a, "--venc")) venc_arg = v;
    else if (!strcmp(a, "--grid")) {
      if (sscanf(v, "%dx%d", &cols, &rows) != 2) cols = 0;
    } else if (!strcmp(a, "--max-k")) max_k = atoi(v);
    else if (!strcmp(a, "--hz")) hz = (unsigned)strtoul(v, NULL, 10);
    else if (!strcmp(a, "--stats-s")) stats_s = (unsigned)strtoul(v, NULL, 10);
    else {
      usage();
      return 2;
    }
  }
  int vw = 0, vh = 0;
  struct sockaddr_in venc;
  memset(&venc, 0, sizeof venc);
  venc.sin_family = AF_INET;
  char vhost[64];
  unsigned vport = 0;
  if ((!udp_port == !uart) || udp_port > 65535 || (!font_path[0] && !font_path[1]) || !baud || hz < 4 || hz > 50 || !stats_s || cols < 1 ||
      rows < 1 || cols > DP_COLS_MAX || rows > DP_ROWS_MAX || max_k < 0 ||
      (video && (sscanf(video, "%5dx%5d", &vw, &vh) != 2 || !size_ok(vw, vh))) ||
      sscanf(venc_arg, "%63[^:]:%u", vhost, &vport) != 2 || !vport || vport > 65535 ||
      inet_pton(AF_INET, vhost, &venc.sin_addr) != 1 || (keepalive && !uart)) {
    usage();
    return 2;
  }
  venc.sin_port = htons((uint16_t)vport);

  sigset_t wait_mask;
  wbn_signals(&wait_mask);

  const int in = uart ? wbn_uart_open("wbn_osd", uart, baud) : wbn_udp_bind("wbn_osd", bind_addr, udp_port);
  if (in < 0) return in == -2 ? 2 : 1;
  printf("{\"ev\":\"up\",\"backend\":\"%s\",\"input\":\"%s\",\"grid\":\"%dx%d\",\"hz\":%u,\"video\":\"%s\"}\n",
         osd_backend_name, uart ? uart : "udp", cols, rows, hz, video ? video : "venc");
  fflush(stdout);

  static msp_dp d;
  msp_dp_init(&d, cols, rows);
  static osd_canvas cv;
  osd_layout lay;
  osd_font font = {NULL, 0, 0, 0};  // kept across rebuilds while the cell size holds
  const char* font_used = "";
  uint16_t* buf = NULL;  // the window, drawn here, committed rect by rect
  int open = 0, fallback = 0, failed = 0, full_pending = 0;
  uint64_t renders = 0, commits = 0, rects = 0, commit_err = 0, rebuilds = 0, keepalives = 0;
  uint64_t fail_since = 0, last_draw_us = 0, retry_at = 0, last_commit_us = 0;
  int size_misses = 0;  // venc polls in a row without a size
  uint32_t last_gen = 0;
  const uint64_t t0 = wbn_now_us(), tick_us = 1000000u / hz;
  uint64_t next_tick = t0, next_stats = t0 + (uint64_t)stats_s * 1000000u, next_size = t0;

  while (!wbn_stop && !failed) {
    const uint64_t now0 = wbn_now_us();
    uint64_t due = next_tick < next_stats ? next_tick : next_stats;
    if (!video && next_size < due) due = next_size;
    const uint64_t left = due > now0 ? due - now0 : 0;
    const struct timespec wait = {(time_t)(left / 1000000u), (long)(left % 1000000u) * 1000};
    struct pollfd p = {in, POLLIN, 0};
    if (ppoll(&p, 1, &wait, &wait_mask) < 0 && errno != EINTR) {
      fprintf(stderr, "wbn_osd: ppoll: %s\n", strerror(errno));
      failed = 1;
    }
    wbn_stop_pending();
    const uint64_t now = wbn_now_us();
    if (p.revents & POLLIN) {
      for (int k = 0; k < 64; k++) {  // drain, bounded
        uint8_t b[2048];
        const ssize_t n = read(in, b, sizeof b);
        if (n <= 0) break;
        msp_dp_feed(&d, b, (size_t)n);
      }
    }
    if (uart && (p.revents & (POLLERR | POLLHUP | POLLNVAL))) {
      fprintf(stderr, "wbn_osd: %s: the UART failed\n", uart);
      failed = 1;
    }
    if (d.generation != last_gen) {
      last_gen = d.generation;
      last_draw_us = now;
    }

    // The source size: venc's, polled; unknown means no overlay (venc gone).
    if (!video && now >= next_size) {
      int w = vw, h = vh, nw = 0, nh = 0;
      if (!venc_size(&venc, &nw, &nh)) {
        size_misses = 0;
        w = nw;
        h = nh;
      } else if (++size_misses == 2) {  // one slow answer (a mode switch) is not "venc gone"
        w = h = 0;
        printf("{\"ev\":\"size_unknown\",\"hint\":\"venc down, or video0.size is auto: use --video\"}\n");
        fflush(stdout);
      }
      next_size = now + (size_misses ? 1000000u : 5000000u);
      if (w != vw || h != vh) {
        vw = w;
        vh = h;
        open = 0;
        osd_backend_close();
        retry_at = 0;
      }
    }
    // Commits failing this long: rebuild.
    if (open && fail_since && now - fail_since >= REBIND_AFTER_MS * 1000u) {
      open = 0;
      osd_backend_close();
      retry_at = 0;
    }
    if (!wbn_stop && !open && vw && now >= retry_at) {
      rebuilds++;
      fail_since = 0;
      full_pending = 0;
      // The cell that fills the video, then (when only the overlay refused
      // it) the proven 1272x720 window.
      const int caps[2] = {max_k, FALLBACK_K};
      for (int i = 0; i < 2 && !open; i++) {
        if (osd_layout_calc(vw, vh, cols, rows, caps[i], &lay)) break;
        if (font.glyph_w != lay.cell_w || font.glyph_h != lay.cell_h) {
          osd_font_free(&font);
          if (font_load(font_path, lay.cell_w, lay.cell_h, &font, &font_used)) break;
        }
        free(buf);
        if (!(buf = (uint16_t*)calloc((size_t)lay.w * (size_t)lay.h, sizeof *buf))) break;
        if (!osd_backend_open(&lay, vw, vh)) {
          open = 1;
          fallback = i;
        } else if (lay.k <= FALLBACK_K) {
          break;
        }
      }
      if (open) {
        osd_canvas_reset(&cv);  // the buffer and the overlay are both clear
        printf("{\"ev\":\"overlay\",\"video\":\"%dx%d\",\"k\":%d,\"cell\":\"%dx%d\",\"window\":[%d,%d,%d,%d],"
               "\"fallback\":%s,\"font\":\"%s\"}\n",
               vw, vh, lay.k, lay.cell_w, lay.cell_h, lay.x, lay.y, lay.w, lay.h, fallback ? "true" : "false",
               font_used);
      } else {
        retry_at = now + RETRY_MS * 1000u;
        printf("{\"ev\":\"overlay_failed\",\"video\":\"%dx%d\"}\n", vw, vh);
      }
      fflush(stdout);
    }

    if (now >= next_tick) {
      next_tick += tick_us;
      if (next_tick <= now) next_tick = now + tick_us;  // no catching up after a stall
      if (open) {
        static osd_rect r[OSD_RECTS_MAX];
        int n = osd_canvas_update(&cv, &d, &font, &lay, now / 1000u, buf, lay.w, r);
        if (full_pending) {  // the last commit failed: whatever it carried, send it all
          r[0] = (osd_rect){0, 0, lay.w, lay.h};
          n = 1;
        }
        // A static screen still commits now and then: on CV610 a venc restart
        // deletes the region, and only a failing commit says so.
        if (n || now - last_commit_us >= IDLE_COMMIT_MS * 1000u) {
          last_commit_us = now;
          renders += n != 0;  // commits that carried a change; idle ones are commits + commit_err - renders
          rects += (uint64_t)n;
          full_pending = osd_backend_commit(buf, lay.w, r, n) != 0;
          if (full_pending) {
            commit_err++;
            if (!fail_since) fail_since = now;
          } else {
            commits++;
            fail_since = 0;
          }
        }
      }
      if (keepalive && now - last_draw_us >= KEEPALIVE_MS * 1000u) {
        const uint8_t pl[2] = {(uint8_t)cols, (uint8_t)rows};
        uint8_t req[8];
        if (write(in, req, msp_frame(req, '<', MSP_SET_OSD_CANVAS, pl, 2)) > 0) keepalives++;
        last_draw_us = now;
      }
    }

    if (now >= next_stats || wbn_stats || wbn_stop || failed) {
      wbn_stats = 0;
      next_stats = now + (uint64_t)stats_s * 1000000u;
      printf("{\"ev\":\"stats\",\"t\":%" PRIu64 ",\"video\":\"%dx%d\",\"open\":%s,\"k\":%d,\"fallback\":%s"
             ",\"msp\":{\"frames\":%" PRIu64 ",\"bad\":%" PRIu64 ",\"draws\":%" PRIu64 ",\"writes\":%" PRIu64
             ",\"clears\":%" PRIu64 ",\"dropped\":%" PRIu64 ",\"clipped\":%" PRIu64 ",\"heartbeats\":%" PRIu64 "}"
             ",\"osd\":{\"renders\":%" PRIu64 ",\"rects\":%" PRIu64 ",\"commits\":%" PRIu64 ",\"commit_err\":%" PRIu64
             ",\"rebuilds\":%" PRIu64 ",\"keepalives\":%" PRIu64 "}}\n",
             (now - t0) / 1000000u, vw, vh, open ? "true" : "false", open ? lay.k : 0, fallback ? "true" : "false",
             d.frames, d.bad, d.draws, d.writes, d.clears, d.dropped, d.clipped, d.heartbeats, renders, rects, commits,
             commit_err, rebuilds, keepalives);
      fflush(stdout);
    }
  }
  osd_backend_close();
  osd_font_free(&font);
  free(buf);
  close(in);
  return failed;
}
