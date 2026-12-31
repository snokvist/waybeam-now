// SPDX-License-Identifier: GPL-2.0-only
// now_link: the link (docs/ARCHITECTURE.md §4–§7). Both ends run the same
// program with opposite roles. Applications talk to it through Unix datagram
// sockets, one per stream and direction (D12, D13): a datagram in is one DATA
// frame on the air, a DATA frame delivered is one datagram out.
//
// Threads (§5.6):
// - reader: drains the control socket and the tunnel into the bounded stream
//   queues; control drops its oldest (D5);
// - sender: reads venc's video socket before each pop (D42); video holds
//   while its queue is full (D37), so a backlog waits in the kernel and
//   stalls the encoder. Receipts every 25 ms, then control, then video
//   (blind to the group address while the link is down, D23). No pacer,
//   no in-flight bound, no rate loop (D20, D6): the send call and the video
//   hold it causes (D37) are the only backpressure, and the chip expires
//   what waits too long;
// - main: the radio's receive queue, the receiver rules, delivery to the
//   output sockets without blocking, the once-a-second NDJSON line on stdout
//   (through a thread of its own, src/line_out.h).
//
// The capacity statement (§6, WIRE §9) goes every 100 ms to each
// --statement-out socket, from the main thread, never waiting.
//
// Control needs --psk on both ends (D29): without it there is no control
// stream, and the control sockets are refused. With --tun (D32) control is
// an IP tunnel instead of the control sockets: every packet on the TUN
// interface is one control datagram, under two rate caps, and on the ground
// CRSF RC frames to port 14550 take the RC slot (src/tunnel.h).
// --tun-udp (D38) is the ground's tunnel over a loopback UDP port instead of
// wbn0, for an app without root; now_link_run (D38) is the link as a call.
#include <netinet/in.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <future>
#include <cinttypes>
#include <cstdio>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "health_http.h"
#include "now/now_link.h"
#include "auto_rule.h"
#include "capabilities.h"
#include "now/settings.h"
#include "tx_power.h"
#include "settings_text.h"
#include "ground_report.h"
#include "jump.h"
#include "line_out.h"
#include "scan.h"
#include "state.h"
#include "tunnel.h"
#include "now/fec.h"
#include "now/health.h"
#include "now/link.h"
#include "now/radio.h"
#include "now/sockets.h"

using namespace now;

namespace {

constexpr uint64_t kReceiptIntervalUs = Link::kReceiptIntervalMs * 1000;
constexpr uint64_t kStatementIntervalUs = 100000;  // WIRE §9


struct Opts {
  std::string adapter;
  std::string fw_dir;  // MT7921 / MT7922
  uint8_t role = 0;
  std::optional<uint16_t> link_id_flag;  // --link-id, --channel: the defaults while the state has none
  std::optional<uint8_t> channel_flag;
  uint16_t link_id = 0;  // resolved by resolve_state (D30, D31)
  uint8_t channel = 36;
  std::string state = kStateDir;       // D30/D31: link_id and channel kept here
  std::optional<bool> narrow_flag;  // --width, a ground's: the default while the state has none
  bool narrow = false;  // the channel is 10 MHz wide: a ground's from the state, a camera's its mode's
  uint8_t mode = 0;  // D39: a camera's throughput mode, from the state directory (kModes)
  std::optional<int> txpwr_qdb;
  bool txpwr_auto = false;       // D52: a camera's
  std::optional<int> txpwr_max;  // D52: a camera's limit
  std::string video_in, control_in, video_out, control_out, live_out;
  std::vector<std::string> statement_out;
  uint16_t http_port = kHealthHttpPort;  // 0: no health page
  bool http_local = false;               // D38: the page on 127.0.0.1 only
  unsigned tx_report = 8;  // a TX report on every Nth frame; 0: none (ARCHITECTURE §8, D25)
  unsigned retry = RadioCfg{}.retry_limit;  // the chip's retry limit (D33)
  int aifs_us = -1, cw = -1, fast_edca = -1;  // D47: -1 = the chip's own; a camera's are filled in parse()
  int range_km = 0;         // D47: a ground's range, as its AIFS unless --aifs is given; 0 = none
  bool access_asked = false;   // one of the three given: refused on a chip that does not apply them
  bool shared_channel = false; // D47: a camera keeps the chip's own access
  bool stbc = true;        // D26; --no-stbc for a board with a bad second TX chain
  int8_t ldpc = -1;        // D53: a camera's video LDPC-coded, blind too, from kLdpcMinMpdu up; the rest stays BCC. 1 on, 0 off, -1 on where the chip can send it
  bool fast_ack = false;   // D48
  std::optional<uint8_t> crystal;  // bench: the crystal code to start from
  bool mute = false;       // no ACKs, no receipts, so the peer stays down and sends blind (D23)
  bool view_only() const { return mute && role == 1; }  // a muted ground: nothing at all is sent
  bool mute_usr1 = false;  // bench: SIGUSR1 toggles the receipts at run time (B3)
  int8_t usb_agg = -1;     // D41: 1 on, 0 off, -1 on for an RTL8733B camera (RadioCfg)
  bool verbose = false;
  std::string psk;         // D29: the PSK file; empty = no control
  bool tun = false;        // D32: control is the IP tunnel wbn0
  uint16_t tun_udp = 0;    // D38: the tunnel's UDP on this local port, without wbn0 (ground)
  std::string ear;         // D35: a second adapter that only receives (ground)
  bool retired_home = false;  // D45: --home given; ignored so an older conf still starts
};

// D29: a PSK file is 32 hex digits (optionally a trailing newline), readable
// by its owner only.
bool load_psk(const std::string& path, Psk* k, std::string* err) {
  struct stat sb;
  if (stat(path.c_str(), &sb) != 0) return *err = "psk: cannot stat " + path, false;
  if (sb.st_mode & 077) return *err = "psk: " + path + " is readable by others (chmod 600)", false;
  FILE* f = std::fopen(path.c_str(), "r");
  if (!f) return *err = "psk: cannot open " + path, false;
  char hex[40] = {};
  const size_t n = std::fread(hex, 1, sizeof hex - 1, f);
  std::fclose(f);
  size_t len = n;
  while (len && (hex[len - 1] == '\n' || hex[len - 1] == '\r')) len--;
  if (len != 32) return *err = "psk: " + path + " must hold 32 hex digits", false;
  auto nib = [](char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
  };
  for (size_t i = 0; i < 32; i++)
    if (nib(hex[i]) < 0) return *err = "psk: " + path + " must hold 32 hex digits", false;
  for (size_t i = 0; i < 16; i++) (*k)[i] = uint8_t(nib(hex[2 * i]) << 4 | nib(hex[2 * i + 1]));
  return true;
}

// D43: "-40" -> -40, a TX power offset from POST /txpwr; -127..0 qdB only.
std::optional<int> parse_qdb(const std::string& s) {
  int v;
  const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
  if (ec != std::errc() || p != s.data() + s.size() || v < -127 || v > 0) return std::nullopt;
  return v;
}

void usage() {
  std::fprintf(stdout,
               "usage: now_link --adapter VID:PID[@BUS-PORT]|fd:N --role camera|ground [options]\n"
               "  --role               camera (or 0) sends the video, ground (or 1) receives it\n"
               "       now_link --capabilities   the adapters, channels and modes as JSON, and exit\n"
               "  pci:DDDD:BB:DD.F     ground: a PCIe card (a build with NOW_PCIE, as a PC's is), bound to vfio-pci; pci-direct:... without an IOMMU,\n"
               "                       only under devourer's tests/pcie_direct_run.py\n"
               "  --fw-dir DIR         an MT7921 / MT7922's firmware files, decompressed (default /lib/firmware/mediatek)\n"
               "  fd:N                 an open usbfs fd (Android's UsbManager): no discovery, no reset (D38)\n"
               "  --link-id HEX        16-bit link id while the state directory has none (default: the\n"
               "                       camera draws one and keeps it, D30; the ground uses 5742)\n"
               "  --channel N          5 GHz channel, while the state directory has none (default 36)\n"
               "  --width 20|10        ground: that channel's width in MHz, while the state directory has none (default\n"
               "                       20). 10 is the 1500 kbit/s mode's; a camera's goes by its mode\n"
               "  --state DIR          where the link id, the channel and a camera's mode are kept (default " NOW_STATE_DIR ")\n"
               "  --txpwr-qdb N|auto   TX power offset, quarter dB, relative to the chip default; auto: a camera's,\n"
               "                       steered by how the ground hears it, at most the limit\n"
               "  --txpwr-max-qdb N    a camera's TX power limit, -127..0: no power over it is taken (default: none)\n"
               "  --video-in PATH      bind: datagrams to send on the video stream\n"
               "  --control-in PATH    bind: datagrams to send on the control stream\n"
               "  --video-out PATH     send received video datagrams to this socket\n"
               "  --control-out PATH   send received control datagrams to this socket\n"
               "  --live-out PATH      send each /live snapshot (one JSON object, every 50 ms) to this socket\n"
               "  (a PATH may be @name: an abstract socket; waybeam_venc unix://name sends to @name;\n"
               "   an output is an absolute path, @name, or udp://A.B.C.D:PORT, e.g. waybeam-hub's RTP input)\n"
               "  --psk FILE           the pre-shared key: exactly 32 hex digits (trailing newlines ok),\n"
               "                       mode 600. Control works only with\n"
               "                       the same key on both ends (D29); without it, video only\n"
               "  --tun                control is an IP tunnel, wbn0: camera 10.5.0.1, ground 10.5.0.2, MTU 1400,\n"
               "                       capped at 500 kbit/s (port 14550: 200); needs --psk, replaces the\n"
               "                       control sockets (D32)\n"
               "  --tun-udp PORT       ground: the tunnel's UDP without wbn0 or root (D38): 127.0.0.1:PORT\n"
               "                       to and from the camera's port 14550, for the first local sender only\n"
               "  --statement-out PATH send the capacity statement here every 100 ms (repeatable); a camera\n"
               "                       always sends it to " NOW_STATEMENT_SOCKET " as well, for wbn_venc\n"
               "  --http-port N        the link health page and /health JSON (default 8093; 0 = off)\n"
               "  --http-local         the health page on 127.0.0.1 only, not every network (D38)\n"
               "  --retry N            the chip's retry limit, 1..16 (default 7, D33)\n"
               "  --aifs US            D47: the data queue's AIFS in µs, 0..255 (the chip's own: 43). A camera's\n"
               "                       default is 25, with --cw 0: shorter than the ground's, so the two\n"
               "                       never start together. On a ground: 43 and 7 more for each km of\n"
               "                       range, and no more than 220 (a stock camera waits 250 itself; a\n"
               "                       stock RTL8812EU camera loses receipts from about 110). An MT7612U's own is 34;\n"
               "                       it takes whole slots, rounded up, and 151 at most; an MT7921 / MT7922 133\n"
               "  --range-km N         D47, ground only: that --aifs for a range of N km, 0..20 (0: the chip's\n"
               "                       own); --aifs, when given, wins. An MT7612U stops at 15, an MT7921 / MT7922 at 12; refused on an\n"
               "                       RTL8812AU, as --aifs is\n"
               "  --cw N               D47, camera only: its contention window in slots, 0, 1, 3, 7 .. 1023\n"
               "                       (default 0: no backoff; the chip's own: 15)\n"
               "  --fast-edca N        D47, camera only: the chip waits about 250 µs before it contends\n"
               "                       again while N or fewer frames are queued, 0..127 (default 0: no\n"
               "                       wait; the chip's own: 6)\n"
               "  --shared-channel     D47, camera: another link uses this channel, so keep the chip's own\n"
               "                       access (backoff and all) instead of the three defaults above\n"
               "  --fast-ack           D48: ACKs of frames at MCS3 and up go at 24 Mbit/s, not 6 (16 µs less\n"
               "                       an airing). It gains air only on both ends. Not on the RTL8812AU or\n"
               "                       RTL8812BU\n"
               "  --crystal N          bench: the crystal code to start from (0 to 127)\n"
               "  --no-ldpc            camera only: its video BCC-coded. It is LDPC on every adapter that can\n"
               "                       send it (D53); --ldpc asks for it, and refuses one that cannot\n"
               "  --no-stbc            no STBC (D26), for a board whose second TX chain sends badly\n"
               "  --tx-report N        a chip TX report on every Nth frame, the health report's airings\n"
               "                       and chip-drop sensor, and a camera's early link-down (D49)\n"
               "                       (default 8; 0 = off)\n"
               "  --mute               a ground: view only (D50). It sends nothing (no ACK, receipt, control,\n"
               "                       jump or mode) and still delivers the video, which arrives blind (D23)\n"
               "                       unless another ground is linked. Its verdict is what it hears.\n"
               "                       A camera (bench only): no ACKs and no receipts\n"
               "  --mute-usr1          bench only: SIGUSR1 turns this end's receipts off, the next one on\n"
               "                       again (BENCH B3); ACKs are still answered\n"
               "  --usb-agg on|off     up to 3 queued frames per USB transfer (D41). Default: on for a camera\n"
               "                       on an RTL8733B (BENCH B4), else off; on is refused other than on an\n"
               "                       RTL8733B/8822B/8822E; a ground ignores it\n"
               "  --ear VID:PID[@BUS-PORT]|fd:M  ground: a second adapter that only receives (no ACK, never\n"
               "                       sends), on the link's channel; its frames join the link's\n"
               "                       (D35)\n"
               "  -v                   devourer log at info, and its event lines on stdout\n");
}

// A whole number, lo..hi, and nothing after it.
bool num(const char* v, long lo, long hi, long* out) {
  char* end = nullptr;
  *out = std::strtol(v, &end, 10);
  return end != v && !*end && *out >= lo && *out <= hi;
}

// False: what is wrong is on stderr, with the option's name.
bool parse(int argc, char** argv, Opts* o) {
  bool role = false;
  const char* bad_power = nullptr;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    bool no_value = false;
    auto val = [&]() -> const char* {
      if (i + 1 < argc) return argv[++i];
      no_value = true;
      return nullptr;
    };
    const char* v = nullptr;
    auto bad = [&](const char* need) {
      std::fprintf(stderr, "now_link: %s \"%s\": need %s\n", a.c_str(), v, need);
      return false;
    };
    long n = 0;
    if (a == "--adapter" && (v = val())) o->adapter = v;
    else if (a == "--fw-dir" && (v = val())) o->fw_dir = v;
    else if (a == "--role" && (v = val())) {
      const std::string r = v;
      if (r != "0" && r != "1" && r != "camera" && r != "ground") return bad("camera (0) or ground (1)");
      o->role = r == "1" || r == "ground";
      role = true;
    }
    else if (a == "--link-id" && (v = val())) {
      if (!(o->link_id_flag = parse_link_id(v))) return bad("4 hex digits, not 0000");  // D30
    }
    else if (a == "--state" && (v = val())) o->state = v;
    else if (a == "--channel" && (v = val())) {
      if (!(o->channel_flag = parse_channel(v))) return bad("a 5 GHz channel, 20 MHz: 36, 40, 44, ...");  // §3
    }
    else if (a == "--txpwr-qdb" && (v = val())) {
      o->txpwr_auto = !std::strcmp(v, "auto");
      bad_power = nullptr;
      if (!o->txpwr_auto) {
        if (*v && !num(v, -1000, 1000, &n)) bad_power = v;  // (the chip clamps it) what then: the role says, below
        o->txpwr_qdb = int(n);  // an empty one, a conf's TXPWR_QDB="", is 0: a camera must start
      }
    }
    else if (a == "--txpwr-max-qdb" && (v = val())) {  // a bad one is no reason for a camera not to start
      if (!(o->txpwr_max = parse_qdb(v))) std::fprintf(stderr, "now_link: --txpwr-max-qdb %s ignored: need -127..0\n", v);
    }
    else if (a == "--video-in" && (v = val())) o->video_in = v;
    else if (a == "--control-in" && (v = val())) o->control_in = v;
    else if (a == "--video-out" && (v = val())) o->video_out = v;
    else if (a == "--live-out" && (v = val())) o->live_out = v;
    else if (a == "--control-out" && (v = val())) o->control_out = v;
    else if (a == "--statement-out" && (v = val())) o->statement_out.push_back(v);
    else if (a == "--http-port" && (v = val())) {
      if (!num(v, 0, 65535, &n)) return bad("a port, or 0 for off");
      o->http_port = uint16_t(n);
    }
    else if (a == "--http-local") o->http_local = true;
    else if (a == "--tx-report" && (v = val())) {
      if (!num(v, 0, 1000000, &n)) return bad("a number of frames, or 0 for off");
      o->tx_report = unsigned(n);
    }
    else if (a == "--retry" && (v = val())) {
      if (!num(v, 1, 16, &n)) return bad("1 to 16");
      o->retry = unsigned(n);
    }
    else if (a == "--aifs" && (v = val())) {  // D47, and the next two
      if (!num(v, 0, 255, &n)) return bad("0 to 255 (us)");
      o->aifs_us = int(n);
      o->access_asked = true;
    }
    else if (a == "--cw" && (v = val())) {
      if (!num(v, 0, 1023, &n) || (n & (n + 1))) return bad("0, 1, 3, 7, 15 .. 1023");
      o->cw = int(n);
      o->access_asked = true;
    }
    else if (a == "--fast-edca" && (v = val())) {
      if (!num(v, 0, 127, &n)) return bad("0 to 127 (frames)");
      o->fast_edca = int(n);
      o->access_asked = true;
    }
    else if (a == "--range-km" && (v = val())) {
      static_assert(kRangeKmMax == 20);
      if (!num(v, 0, kRangeKmMax, &n)) return bad("0 to 20 (km)");
      o->range_km = int(n);
    }
    else if (a == "--shared-channel") o->shared_channel = true;
    else if (a == "--psk" && (v = val())) o->psk = v;
    else if (a == "--tun") o->tun = true;
    else if (a == "--tun-udp" && (v = val())) {
      if (!num(v, 1, 65535, &n)) return bad("a port");
      o->tun_udp = uint16_t(n);
    }
    else if (a == "--no-stbc") o->stbc = false;
    else if (a == "--ldpc") o->ldpc = 1;
    else if (a == "--no-ldpc") o->ldpc = 0;
    else if (a == "--fast-ack") o->fast_ack = true;
    else if (a == "--width" && (v = val())) {
      if (std::strcmp(v, "10") && std::strcmp(v, "20")) return bad("10 or 20 (MHz)");
      o->narrow_flag = !std::strcmp(v, "10");
    }
    else if (a == "--crystal" && (v = val())) {
      if (!num(v, 0, 127, &n)) return bad("0 to 127");
      o->crystal = uint8_t(n);
    }
    else if (a == "--mute") o->mute = true;
    else if (a == "--mute-usr1") o->mute_usr1 = true;
    else if (a == "--usb-agg" && (v = val())) {
      if (std::strcmp(v, "on") && std::strcmp(v, "off")) return bad("on or off");
      o->usb_agg = !std::strcmp(v, "on");
    }
    else if (a == "--ear" && (v = val())) o->ear = v;
    else if (a == "--home" && (v = val())) o->retired_home = true;
    else if (a == "-v") o->verbose = true;
    else {
      std::fprintf(stderr, no_value ? "now_link: %s needs a value\n" : "now_link: unknown option \"%s\"\n", a.c_str());
      return false;
    }
  }
  if (!role) {  // never a default: a ground started as a camera draws a link id and keeps it (D30)
    std::fprintf(stderr, "now_link: --role is missing: camera (0) or ground (1)\n");
    return false;
  }
  if (bad_power) {
    std::fprintf(stderr, "now_link: --txpwr-qdb \"%s\": need a number of quarter dB, or auto%s\n", bad_power, o->role == 0 ? "; -48 it is" : "");
    if (o->role == 1) return false;
    o->txpwr_qdb = -48;  // a camera must start, on a conf's "-48dB" too: low, as S96waybeam-now's default
  }
  if (o->adapter.empty()) {
    std::fprintf(stderr, "now_link: --adapter is missing: VID:PID[@BUS-PORT], see lsusb\n");
    return false;
  }
  if (o->role == 0 && o->narrow_flag) {
    std::fprintf(stderr, "--width is the ground's (--role 1): a camera's goes by its mode\n");
    return false;
  }
  // D40: a camera's statement always goes to wbn_venc's socket, flag or not
  // (as D36's report: nobody listening costs one datagram).
  if (o->role == 0) o->statement_out.push_back(NOW_STATEMENT_SOCKET);  // the last one
  if (o->ldpc >= 0 && o->role != 0) {
    std::fprintf(stderr, "now_link: --ldpc and --no-ldpc are a camera's (--role 0): they are about the video it sends\n");
    return false;
  }
  if (o->role == 1 && (o->cw >= 0 || o->fast_edca >= 0)) {
    std::fprintf(stderr, "--cw/--fast-edca are the camera's (--role 0): a ground set alike collides with it (D47)\n");
    return false;
  }
  if (o->role == 0 && o->range_km) {
    std::fprintf(stderr, "--range-km is the ground's (--role 1): the camera leads it (D47)\n");
    return false;
  }
  // D47: a camera takes the air at once, each value unless given: no wait at a
  // shallow queue, no backoff, AIFS 25. --shared-channel keeps the chip's own.
  if (o->role == 0 && !o->shared_channel) {
    if (o->fast_edca < 0) o->fast_edca = 0;
    if (o->cw < 0) o->cw = 0;
    if (o->aifs_us < 0) o->aifs_us = 25;
  }
  if (o->role == 0 && o->adapter.rfind("pci", 0) == 0) {
    std::fprintf(stderr, "a PCIe card is the ground's (--role 1) adapter only: never tried as a camera\n");
    return false;
  }
  if (!o->ear.empty() && (o->role != 1 || o->ear == o->adapter)) {
    std::fprintf(stderr, "--ear is the ground's (--role 1) second adapter\n");
    return false;
  }
  if (o->psk.empty() && (!o->control_in.empty() || !o->control_out.empty())) {
    std::fprintf(stderr, "--control-in/--control-out need --psk (D29)\n");
    return false;
  }
  if (o->tun && (o->psk.empty() || !o->control_in.empty() || !o->control_out.empty())) {
    std::fprintf(stderr, "--tun needs --psk and replaces --control-in/--control-out (D32)\n");
    return false;
  }
  if (o->tun_udp && (o->tun || o->role != 1 || o->psk.empty() || !o->control_in.empty() || !o->control_out.empty())) {
    std::fprintf(stderr, "--tun-udp is the ground's (--role 1) tunnel without --tun; needs --psk, replaces the control sockets (D38)\n");
    return false;
  }
  return true;
}

// The health page's /live, every 50 ms (D25: a ground app's 15 Hz health bar). Keys: t ms since start, up, v and r
// (the last per-second verdict and reasons), q queue_ms; running totals d
// delivered, l lost, b blind, tn/ta TX reports and their airings, cd chip
// drops, hd host drops, rv video received, rh/ru the receiver's highest and
// unique, rs/rn RSSI sum and count; ra ms since the last receipt; fr/ff/fp the
// FEC filter's recovered packets, failed blocks and parity received
// (include/now/fec.h); am/gm the
// verdict's airings and receipt-gap limits (include/now/health.h), so the
// page draws them where the verdict applies them; cs the control status
// (D29); D32: un tunnel on, ut/ur tunnel bytes out/in, ub/uc bulk and 14550
// cap drops, ks/kr/ke RC sent/replaced/expired, kd/kl RC delivered/lost, kg
// the last second's longest RC gap in ms; D30/D31: ro role, id link id, ch
// channel, sc 1 while a scan runs; bp the home channel's busy % (ground
// only, -1 none) and bt 1 when this radio sent in those windows; the ear:
// ea 1 while one runs (one lost can be opened again: POST /ear), eo Receiver::ear_only, lt Receiver::late; D39: cap the
// camera's throughput mode as its cap in kbit/s (a camera's own; on a ground
// the one its camera's frames say, and no key before the first of them);
// D46: auto, rung and probe; D23: blind, on a ground while its camera's frames
// come blind (Link::peer_blind). A ground's also: per_s, the rates of the last
// second, and view_only_why, why it should not transmit to this camera, while
// receipts come (both src/ground_report.h); mute while it is one
// that never transmits (--mute; up is then false and the verdict what it hears);
// set, what its camera's SETTINGS last said, for 6 s (D51). Both ends: txq the TX
// power offset the chip last took, txt the one on trial, as asked for (a camera's).
// txm a camera's limit (D52).
constexpr uint64_t kLiveIntervalUs = 50000;  // the loop below wakes at least every 20 ms

// Everything the three threads share, under one mutex.
struct State {
  std::mutex mu;
  // Wakes an idle sender (D42): a push by the reader, a receipt, an announce, stop.
  int wake_fd = -1;
  void wake() const {
    const uint64_t one = 1;
    (void)!write(wake_fd, &one, sizeof one);
  }
  Link link;
  // Cumulative counters, printed as they stand once a second.
  uint64_t sent[kStreams] = {}, send_fail = 0, blind = 0;  // by Stream
  uint64_t judged_delivered = 0, judged_lost = 0, judged_retried = 0;
  // D46: a camera in auto. Its rule, and where its window began: the time and
  // the judged counters then.
  AutoRule auto_rule;
  uint64_t auto_ms = 0, auto_from[5] = {};  // judged delivered, lost, retried; handed; receipts
  uint64_t rx_delivered[2] = {}, rx_dup = 0, heard = 0;
  uint64_t in_bad = 0;         // empty or oversize datagrams (WIRE §4), or not the --tun-udp app's; not sent
  uint64_t in_stale = 0;       // queued in the kernel before the threads started, dropped
  uint64_t in_held_us = 0;     // time the sender held video (D37, D42)
  std::atomic<uint64_t> in_drains{0};  // times the sender emptied the video socket (D37, D42)
  // The tunnel (D32): packets and bytes from wbn0 to the link and from the
  // link to wbn0; drops at the bulk and port-14550 caps; failed writes.
  struct TunCounters {
    uint64_t tx_pkts = 0, tx_bytes = 0, rx_pkts = 0, rx_bytes = 0;
    uint64_t drop_cap = 0, drop_tel = 0, drop_mcast = 0, write_fail = 0;
  } tun;
  // RC (D32): sent is sent[Stream::Rc], frames handed to send() (refusals
  // included, like the other streams); on the receiving end the last RC
  // arrival and this second's longest gap between two.
  uint64_t last_rc_us = 0, sec_rc_gap_max_us = 0, rc_gap_ms = 0;
  int64_t rssi_sum = 0;
  uint64_t rssi_n = 0;
  int64_t rcpt_rssi_sum = 0;  // both as of the last receipt sent
  uint64_t rcpt_rssi_n = 0;
  // Receipts, the beacon (§5.3): own sends that failed; the peer's lost
  // (sequence gaps) and late (over 1.5 intervals after the one before).
  // Peaks are per second, reset at each print.
  uint64_t rcpt_send_fail = 0, rcpt_heard = 0, rcpt_lost = 0, rcpt_late = 0, rcpt_rejected = 0;
  uint32_t last_rcpt_seq = 0;
  uint64_t last_rcpt_us = 0;
  OtherGround other_ground;  // view_only_why
  uint64_t sec_rcpt_gap_max_us = 0, sec_rcpt_tx_gap_max_us = 0;
  uint64_t sec_video_wait_max_ms = 0, sec_video_send_max_us = 0;  // queue wait and send() call, video only
  HeardCount heard_count;  // a ground's loss count
  explicit State(const LinkConfig& c) : link(c) {}
};

// Closes an fd on every return (D38: now_link_run may run again in-process).
struct CloseFd {
  int fd = -1;
  ~CloseFd() {
    if (fd >= 0) close(fd);
  }
};

// D30/D31: the link id and channel from the state directory; the flags are
// only the defaults while a file is absent. A camera without an id takes
// --link-id or draws one, and keeps it. Returns where the id came from.
const char* resolve_state(Opts* o, bool* saved, Logger& lg) {
  if (o->retired_home) lg.warn("--home ignored: the video rate is the mode's (D45)");
  bool bad = false;
  o->channel = o->channel_flag.value_or(36);
  if (const auto ch = read_channel(o->state, &bad)) {
    if (o->channel_flag && *ch != *o->channel_flag)
      lg.warn("--channel {} ignored: {}/channel holds {}", *o->channel_flag, o->state, *ch);
    o->channel = *ch;
  }
  if (bad) lg.warn("{}/channel is not a 5 GHz 20 MHz channel; using {}", o->state, o->channel);
  bad = false;
  if (o->role == 0) o->mode = read_mode(o->state, &bad).value_or(NOW_MODE_AUTO);  // D39; D46: AUTO 50 at first boot. A ground has none
  if (bad) lg.warn("{}/cap is not a mode's cap; using {}", o->state, mode_text(o->mode));
  bad = false;
  o->narrow = o->role == 0 ? mode_narrow(o->mode) : read_width(o->state, &bad).value_or(o->narrow_flag.value_or(false));
  if (bad) lg.warn("{}/width is not 10 or 20; using {}", o->state, o->narrow ? 10 : 20);
  bad = false;
  *saved = false;
  if (const auto id = read_link_id(o->state, &bad)) {
    if (o->link_id_flag && *id != *o->link_id_flag)
      lg.warn("--link-id {:04x} ignored: {}/link_id holds {:04x}", *o->link_id_flag, o->state, *id);
    o->link_id = *id;
    *saved = true;
    return "state";
  }
  if (bad) lg.warn("{}/link_id is not 4 hex digits", o->state);
  if (o->role == 1) {  // a ground's files come from a pick
    o->link_id = o->link_id_flag.value_or(0x5742);
    return "flag";
  }
  o->link_id = o->link_id_flag ? *o->link_id_flag : draw_link_id();
  std::string err;
  if (!(*saved = write_link_id(o->state, o->link_id, &err)))
    lg.error("cannot keep link id {:04x} ({}): it changes at every start until fixed", o->link_id, err);
  return o->link_id_flag ? "flag" : "drawn";
}

}  // namespace

volatile std::sig_atomic_t now_link_receipts_off = 0;

std::string now_link_capabilities() { return capabilities_json(); }

int now_link_run(int argc, char** argv, std::atomic<bool>& stop) {
  if (argc == 2 && !std::strcmp(argv[1], "--capabilities")) {
    std::printf("%s\n", capabilities_json().c_str());
    std::fflush(stdout);
    return 0;
  }
  for (int i = 1; i < argc; i++)
    if (!std::strcmp(argv[i], "--help") || !std::strcmp(argv[i], "-h")) {
      usage();
      std::fflush(stdout);
      return 0;
    }
  Opts o;
  if (!parse(argc, argv, &o)) {
    std::fprintf(stderr, "now_link --help lists the options\n");
    return 64;
  }
  AdapterSpec spec, ear_spec;
  if (!parse_adapter_spec(o.adapter, &spec) || (!o.ear.empty() && !parse_adapter_spec(o.ear, &ear_spec))) {
    std::fprintf(stderr, "bad --adapter or --ear\n");
    return 64;
  }
  // Not with --mute: it sends nothing, so an app may pass its saved range on every start.
  if (o.range_km && o.aifs_us < 0 && !o.mute) {  // D47: asked for, so a chip that does not apply it is refused
    o.aifs_us = range_aifs_us(o.range_km);
    if (const KnownAdapter* k = known_adapter(spec.vid, spec.pid); k && k->aifs_max_us) o.aifs_us = std::min(o.aifs_us, k->aifs_max_us);
    o.access_asked = true;
  }
  if (!o.ear.empty() && (spec.fd >= 0) != (ear_spec.fd >= 0)) {
    std::fprintf(stderr, "--adapter and --ear are both fd:N or both VID:PID (D38)\n");
    return 64;
  }
  auto logger = std::make_shared<Logger>();
  // devourer's event lines, a flushed JSON line per USB transfer and per TX
  // report among its rarer ones (tx.fail, rx.ring), go to no one here: off
  // unless -v, they cost nothing (BENCH B6).
  if (!o.verbose) logger->events().disable();
  bool id_saved = false;
  const char* id_from = resolve_state(&o, &id_saved, *logger);
  std::optional<Psk> psk;
  if (!o.psk.empty()) {
    std::string err;
    psk.emplace();
    if (!load_psk(o.psk, &*psk, &err)) {
      std::fprintf(stderr, "%s\n", err.c_str());
      return 64;
    }
  }

  // Sockets before the radio: a bad path fails fast without claiming USB.
  DgramIn in[2];  // by Stream; each unlinks its own socket file on any exit
  const std::string* in_path[2] = {&o.control_in, &o.video_in};
  // D37: the video socket gets its own depth, the bound on what waits in
  // the kernel while the sender holds. A socket copies the sysctl when it is
  // made, so set it around that one socket and put the system value back.
  int qlen = unix_max_dgram_qlen();
  for (int i = 0; i < 2; i++) {
    std::string err;
    if (in_path[i]->empty()) continue;
    const int sys = qlen;
    const bool set = Stream(i) == Stream::Video && sys >= 0 && set_unix_max_dgram_qlen(TxQueues::kVideoSocketQlen);
    const bool bound = in[i].bind(*in_path[i], &err);
    if (set) {
      qlen = TxQueues::kVideoSocketQlen;
      if (!set_unix_max_dgram_qlen(sys)) logger->warn("could not put net.unix.max_dgram_qlen back to {}", sys);
    } else if (Stream(i) == Stream::Video) {
      logger->warn("could not set net.unix.max_dgram_qlen to {} for the video socket", TxQueues::kVideoSocketQlen);
    }
    if (!bound) {
      std::fprintf(stderr, "%s\n", err.c_str());
      return 64;
    }
  }
  DgramOut out[2] = {DgramOut(o.control_out), DgramOut(o.video_out)};
  std::deque<DgramOut> stmt_out;  // DgramOut does not move; a deque never moves its elements
  for (const auto& p : o.statement_out) stmt_out.emplace_back(p);
  // The camera's link report (WIRE §12) for wbn_rc's OSD; none from a ground.
  DgramOut live_out(o.live_out);  // D25: each /live snapshot, for a ground app; absent or full: that one is missed
  DgramOut report_out(o.role == 0 ? "udp://127.0.0.1:" + std::to_string(NOW_REPORT_PORT) : "");
  bool bad = false;
  auto check = [&bad](const DgramOut& d, const std::string& name) {
    if (d.ok()) return;
    std::fprintf(stderr, "bad output %s\n", name.c_str());
    bad = true;
  };
  check(out[0], o.control_out);
  check(out[1], o.video_out);
  check(live_out, o.live_out);
  for (size_t i = 0; i < stmt_out.size(); i++) check(stmt_out[i], o.statement_out[i]);
  if (bad) return 64;
  // The tunnel before the radio too (D32): no USB is claimed for a run that
  // cannot open it.
  CloseFd tun_close;
  int& tun_fd = tun_close.fd;
  sockaddr_in app{};  // D38: bound to 127.0.0.1:PORT; delivery sends to the app's port
  if (o.tun) {
    std::string terr;
    if ((tun_fd = open_tun(o.role, &terr)) < 0) {
      std::fprintf(stderr, "%s\n", terr.c_str());
      return 2;
    }
  }
  if (o.tun_udp) {  // D38: a loopback UDP socket stands in for wbn0
    app.sin_family = AF_INET;
    app.sin_port = htons(o.tun_udp);
    app.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    tun_fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (tun_fd < 0 || bind(tun_fd, reinterpret_cast<sockaddr*>(&app), sizeof app) != 0) {
      std::fprintf(stderr, "--tun-udp 127.0.0.1:%u: %s\n", o.tun_udp, std::strerror(errno));
      return 2;
    }
  }
  // D38: the app's port, from its first datagram. Only it is served for the
  // run: another local process cannot take over RC or the telemetry.
  std::atomic<uint16_t> tun_app_port{0};

  RadioCfg cfg;
  cfg.channel = o.channel;
  cfg.link_id = o.link_id;
  if (!o.mute) cfg.ack_addr = node_addr(o.link_id, o.role);  // muted: no ACK responder, so no own_addr_only (D24)
  if (o.role != 0) o.txpwr_max.reset(), o.txpwr_auto = false;
  cfg.txpwr_offset_qdb = o.txpwr_qdb;
  if (o.txpwr_max) cfg.txpwr_offset_qdb = std::min(o.txpwr_qdb.value_or(0), *o.txpwr_max);
  if (!spec.pci.empty() || ear_spec.pci.empty()) cfg.fw_dir = o.fw_dir;  // else it is the ear's
  cfg.tx_report = o.tx_report;
  cfg.retry_limit = uint8_t(o.retry);
  cfg.aifs_us = o.aifs_us;
  cfg.cw = o.cw;
  cfg.fast_edca = o.fast_edca;
  cfg.access_asked = o.access_asked;
  cfg.stbc = o.stbc;
  cfg.fast_ack = o.fast_ack;
  cfg.narrow = o.narrow;
  // For 10 MHz, and set for the whole run. The ground alone: with both, each would correct the whole offset. Not a
  // built-in card: its Bluetooth runs on the same crystal.
  cfg.track_crystal = o.role == 1 && spec.pci.empty();
  cfg.crystal = o.crystal;
  cfg.sends_video = o.role == 0;
  cfg.usb_agg = o.usb_agg;
  cfg.log_level = o.verbose ? Logger::Level::Info : Logger::Level::Warn;
  std::string err;
  auto ad = Adapter::open(spec, cfg, logger, &err);
  if (!ad) {
    std::fprintf(stderr, "open: %s\n", err.c_str());
    return 2;
  }
  // D10, D53: a camera sends its video LDPC-coded, so a ground, and its ear, must be able to receive that.
  auto hears_ldpc = [](const Adapter& a, std::string* e) {
    if (a.ldpc_rx()) return true;
    *e = std::string("an ") + a.chip_name() + " cannot receive LDPC, which a camera's video uses: it is for the camera only (D10)";
    return false;
  };
  if (o.role == 1 && !hears_ldpc(*ad, &err)) {
    std::fprintf(stderr, "now_link: --role 1: %s\n", err.c_str());
    return 2;
  }
  if (o.ldpc > 0 && !ad->ldpc_tx()) {
    std::fprintf(stderr, "now_link: --ldpc: %s cannot send LDPC\n", ad->chip_name());
    return 2;
  }
  const bool ldpc = o.role == 0 && o.ldpc != 0 && ad->ldpc_tx();  // not asked for: BCC on a chip that cannot
  if (!ad->bring_up(&err)) {
    std::fprintf(stderr, "bring_up: %s\n", err.c_str());
    return 2;
  }
  o.narrow = ad->narrow();
  if (o.role == 0 && mode_narrow(o.mode) && !o.narrow) o.mode = NOW_MODE_AUTO;  // a chip without 10 MHz: not kept
  // The ear (D35): no ACK responder (one ACKer), so no own_addr_only;
  // it never sends. If it cannot open, the link runs without it.
  std::unique_ptr<Adapter> ear;
  auto ear_cfg = [&] {
    RadioCfg ec = cfg;
    ec.channel = o.channel;  // the home channel now: a jump may have moved it
    ec.narrow = o.narrow;
    ec.track_crystal = ear_spec.pci.empty();
    ec.ack_addr.reset();
    ec.lifetime_us = 0;
    ec.tx_report = 0;
    ec.usb_agg = 0;  // it never sends
    ec.aifs_us = ec.cw = ec.fast_edca = -1;  // so no access values of its own either (D47): with no lifetime the radio would refuse an AIFS
    ec.fast_ack = false;  // nor ACKs (D48)
    ec.fw_dir = ear_spec.pci.empty() ? "" : o.fw_dir;
    return ec;
  };
  if (!o.ear.empty()) {
    if ((ear = Adapter::open(ear_spec, ear_cfg(), logger, &err)) && (!hears_ldpc(*ear, &err) || !ear->bring_up(&err))) ear.reset();
    if (ear && ear->narrow() != o.narrow) ear.reset(), err = "no 10 MHz channel";
    if (!ear) logger->error("ear {}: {}; running without it", o.ear, err);
  }
  // D31, D32, D39: who has the radio's channel or the link's command. Only
  // the HTTP thread (one request at a time) leaves Idle, for a scan, a jump or
  // a mode the page asks for; the main thread runs it and returns to Idle.
  // The sender is quiet during a scan.
  enum : int { kIdle, kScanReq, kScan, kJumpReq, kJump, kModeReq, kSetReq };
  std::atomic<int> owner{kIdle};
  // The ear's: none, asked for by /ear (which writes ear_to, then this), one being closed or opened, running.
  // The HTTP thread only goes from none to asked, the main thread does the rest.
  enum : int { kEarNone, kEarAsked, kEarBusy, kEarOn };
  std::atomic<int> ear_state{ear ? kEarOn : kEarNone};
  AdapterSpec ear_to;
  std::atomic<int> jump_to{0}, home_ch{o.channel};  // the channel a jump asks for; the stored one
  std::atomic<int> mode_to{0};                      // the mode a /mode asks for
  std::atomic<bool> changing{false};                // a jump or a change of width is under way
  std::atomic<bool> narrow_now{o.narrow};           // the width in use, for the HTTP thread
  // The last change of width, for /live: how many were asked for, how it stands, and to which mode.
  struct WidthChange {
    unsigned n = 0;
    const char* state = "";
    uint8_t mode = 0;
  } wc;  // the main thread's
  // D51: the camera setting a /set asks for (the HTTP thread writes it, then owner), and its request number.
  std::vector<uint8_t> set_to;
  uint8_t set_n = uint8_t(draw_epoch() % 255 + 1);
  // The TX power (D51, D52): the HTTP thread's alone, where one is set. A power
  // write waits for a send in progress, so the main thread never makes one: it
  // must see a stuck send (Adapter::watchdog).
  TxPower power(o.txpwr_auto ? std::nullopt : std::optional<int>(o.txpwr_qdb.value_or(0)), o.txpwr_max);
  std::mutex heard_mu;
  PowerHeard heard;                       // under heard_mu: from the receipts, for on_tick
  constexpr int kNotGiven = 1000;  // no power
  int power_given = cfg.txpwr_offset_qdb.value_or(0);  // what the chip last took, as asked for
  if (power_given && !ad->txpwr_qdb()) power_given = kNotGiven;  // refused at bring-up: on_tick asks again
  int power_refused = 0;                  // times in a row
  uint64_t power_retry_us = 0;            // a power the chip refused: again then
  std::atomic<int> power_max{1}, power_trial{1};  // for /live, from on_tick alone: the limit, the power on trial; 1: none
  std::atomic<bool> link_lost{false};     // the link is down, and no jump has it so: published with can_cmd
  std::atomic<bool> alone{false};         // and has been for kAloneUs: no ground to leave behind by a change of width here
  std::atomic<bool> can_cmd{false};  // link up, the key on both ends (a jump, a mode): published four times a second
  LineOut lines;  // before http and the sender: they print too
  HealthHttp http;
  // The channels a scan steps through and a jump may go to, for the page (kChannels).
  // And the modes' caps a /mode may ask for (kModes, D39).
  const std::string chs = "\"chs\":" + channels_json() + ",\"caps\":" + modes_json();
  http.publish_scan("{\"state\":\"idle\",\"hits\":[],\"fail\":[]," + chs + "}");
  http.on_post([&](const std::string& t, bool loopback, bool marked) -> HttpReply {
    auto arg = [&t](const char* k) {
      const size_t p = t.find(k);
      return p == std::string::npos ? std::string() : t.substr(p + std::strlen(k), t.find('&', p) - p - std::strlen(k));
    };
    // D43: a camera's :8093 listens on every address with no Origin check, so
    // it takes settings only from its own settings CGI, on 127.0.0.1.
    if (o.role == 0 && !loopback) return {"403 Forbidden", "a camera takes settings from 127.0.0.1 only\n"};
    if (t.rfind("/txpwr?max=", 0) == 0) {  // D52: the limit, from the camera's own page
      const auto m = parse_qdb(arg("max="));
      if (o.role != 0 || (!m && arg("max=") != "none")) return {"400 Bad Request", "max=-127..0 or none, on a camera\n"};
      power.limit(m);  // applied on the next tick
      return {"200 OK", arg("max=") + "\n"};
    }
    if (t.rfind("/txpwr?", 0) == 0) {  // D43: either end, live; the conf or flag stays the store (D19)
      if (o.role == 0 && t == "/txpwr?qdb=auto") {  // D52; from the limit, on the next tick
        power.set(std::nullopt);
        return {"200 OK", "auto\n"};
      }
      const auto q = parse_qdb(arg("qdb="));
      if (!q) return {"400 Bad Request", "need qdb=N, -127..0\n"};
      // D51: with trial_s=N (a camera's) it goes back by itself, unless keep=1 or a plain /txpwr comes first.
      const std::string ts = arg("trial_s=");
      const int s = ts.empty() ? 0 : std::atoi(ts.c_str());
      if (!ts.empty() && (o.role != 0 || s < 1 || s > TxPower::kMaxTrialS)) return {"400 Bad Request", "trial_s=1..60, on a camera\n"};
      if (arg("keep=") == "1") {  // never applies a power: one that has gone back stays gone
        if (!power.keep(*q, now_us() / 1000)) return {"409 Conflict", "not on trial\n"};
        return {"200 OK", std::to_string(ad->txpwr_qdb()) + "\n"};
      }
      if (!power.allows(*q)) return {"403 Forbidden", "over the camera's limit\n"};
      // The chip says 0 for a refusal too. No trial without a way back: the power it has must apply.
      const int was = ad->txpwr_qdb();
      if (s && was && !ad->set_txpwr_qdb(was).value_or(0)) return {"503 Service Unavailable", "the chip does not set its power\n"};
      const auto a = ad->set_txpwr_qdb(*q);
      if (!a) return {"503 Service Unavailable", "the radio is not up\n"};
      if (*a || !*q) {  // else refused: the power, and a trial, stay as they were
        if (s) power.start_trial(*q, s, now_us() / 1000);
        else power.set(*q);
        power_given = *q;
      }
      return {"200 OK", std::to_string(*a) + "\n"};
    }
    const bool mode = t.rfind("/mode?", 0) == 0;
    if (o.role == 0) {  // D43: the camera's own mode, from its next frame (mode_tick)
      if (!mode) return {};
      const auto m = parse_cap(arg("kbps="));
      if (!m) return {"400 Bad Request", "need kbps=N, a mode's cap, or kbps=auto or auto60\n"};
      if (mode_narrow(*m) && !ad->has_narrow()) return {"409 Conflict", "this adapter has no 10 MHz channel\n"};
      if (changing) return {"409 Conflict", "both ends are changing the channel or its width\n"};
      if (mode_narrow(*m) != narrow_now && !alone) return {"409 Conflict", "a ground is linked, or was a moment ago: change to or from 10 MHz there, so that both ends change\n"};
      mode_to = *m;
      owner = kModeReq;
      return {"202 Accepted", "from the next frame\n"};
    }
    if (t.rfind("/ear?", 0) == 0) {  // another ear, or the first, while the link runs: whoever runs now_link knows what is plugged in
      if (!loopback || !marked) return {"403 Forbidden", "from this computer only, with the header X-Waybeam: 1\n"};
      AdapterSpec s;
      if (!parse_adapter_spec(arg("adapter="), &s) || s.bus < 0 || s.port.empty())  // (any id, as --ear: the chip says whether it can)
        return {"400 Bad Request", "need adapter=VID:PID@BUS-PORT\n"};
      if (spec.fd >= 0) return {"409 Conflict", "not with an adapter given as fd:N\n"};
      if (s.vid == spec.vid && s.pid == spec.pid && s.bus == spec.bus && s.port == spec.port) return {"409 Conflict", "that is the link's own\n"};
      if (const KnownAdapter* k = known_adapter(s.vid, s.pid); narrow_now && k && !k->narrow)  // others: once open, below
        return {"409 Conflict", "that adapter has no 10 MHz channel, and the link is on one\n"};
      if (ear_state != kEarNone) return {"409 Conflict", ear_state == kEarOn ? "there is one\n" : "one is being opened or closed\n"};
      ear_to = s;
      ear_state = kEarAsked;
      return {"202 Accepted", "opening\n"};
    }
    if (t != "/scan" && t.rfind("/pick?", 0) != 0 && t.rfind("/jump?", 0) != 0 && t.rfind("/set?", 0) != 0 && !mode) return {};
    if (owner != kIdle) return {"409 Conflict", "a scan, a jump or a setting is under way\n"};
    if (t == "/scan") {
      owner = kScanReq;
      return {"202 Accepted", "scanning\n"};
    }
    // A pick: keep it, then exit so the service loop restarts on it.
    if (mode) {  // D39: the camera changes; nothing is written here
      const auto m = parse_cap(arg("kbps="));
      if (!m) return {"400 Bad Request", "need kbps=N, a mode's cap, or kbps=auto or auto60\n"};
      if (!can_cmd) return {"409 Conflict", "needs the link up with the key on both ends\n"};
      if (mode_narrow(*m) && !ad->has_narrow()) return {"409 Conflict", "this adapter has no 10 MHz channel\n"};
      mode_to = *m;
      owner = kModeReq;
      return {"202 Accepted", "asking the camera\n"};
    }
    if (t.rfind("/set?", 0) == 0) {  // D51: a camera setting; its helper answers in /live's `set`
      if (!marked) return {"403 Forbidden", "needs the header X-Waybeam: 1\n"};
      const std::string s = t.substr(5);
      if (s.size() > kSetTextMax || !setting_ok(s)) return {"400 Bad Request", "need one name=value\n"};
      if (!can_cmd) return {"409 Conflict", "needs the link up with the key on both ends\n"};
      set_n = uint8_t(set_n % 255 + 1);
      set_to.assign({kCmdSet, set_n});
      set_to.insert(set_to.end(), s.begin(), s.end());
      owner = kSetReq;
      return {"202 Accepted", std::to_string(set_n) + "\n"};
    }
    const auto ch = parse_channel(arg("channel="));
    if (t.rfind("/jump?", 0) == 0) {  // both ends move; nothing is written until it holds
      if (!ch) return {"400 Bad Request", "need channel=N, a 5 GHz 20 MHz channel\n"};
      if (*ch == home_ch) return {"409 Conflict", "already on that channel\n"};
      if (!can_cmd) return {"409 Conflict", "needs the link up with the key on both ends\n"};
      jump_to = *ch;
      owner = kJumpReq;
      return {"202 Accepted", "jumping\n"};
    }
    const auto id = parse_link_id(arg("link_id="));
    const std::string ws = arg("width=");
    if (!ch || !id || (!ws.empty() && ws != "10" && ws != "20")) return {"400 Bad Request", "need channel=N&link_id=HHHH, and width=10 at 10 MHz\n"};
    std::string werr;
    if (!write_pick(o.state, *ch, *id, ws == "10", &werr)) return {"500 Internal Server Error", werr + "\n"};
    lines.print("{\"ev\":\"pick\",\"channel\":%u,\"width\":%d,\"link_id\":\"%04x\"}\n", *ch, ws == "10" ? 10 : 20, *id);
    stop = true;  // exit 0; the service loop starts now_link on the pick
    return {"200 OK", "saved; restarting\n"};
  });
  http.on_tick([&] {  // D51: a trial's way back; D52: auto. After each request, or 200 ms
    const uint64_t now = now_us();
    const bool lost = link_lost;
    PowerHeard h;
    {
      std::lock_guard<std::mutex> lk(heard_mu);
      h = heard.take();
    }
    const int want = power.want(lost, h, now / 1000);
    power_max = power.max().value_or(1);
    if (want != power_given) {
      if (now < power_retry_us) return;
      const int from = ad->txpwr_qdb();
      const auto a = ad->set_txpwr_qdb(want);
      if (!a || (!*a && want)) {  // refused: again, until it takes; said once
        if (!power_refused++) logger->error("TX power: the chip did not go to {} qdB; trying on", want);
        power_retry_us = now + (power_refused < 10 ? 500000 : 10000000);  // some never will
        return;
      }
      power_retry_us = 0, power_refused = 0;
      lines.print("{\"ev\":\"txpwr\",\"from\":%d,\"to\":%d,\"heard\":%d,\"lost\":%u,\"retried\":%u,\"up\":%s}\n",
                  from, *a, h.dbm, h.lost, h.retried, lost ? "false" : "true");
      power_given = want;
    }
    power_trial = power.trial().value_or(1);  // over once its way back was taken
  });
  if (!http.start(o.http_port, o.http_local, &err))  // its thread runs on either way: the power's (on_tick)
    logger->warn("health page off: {}", err);  // the link runs without it
  const uint32_t epoch = draw_epoch();
  lines.print("{\"ev\":\"up\",\"chip\":\"%s\",\"adapter\":\"%s\",\"role\":%u,\"link_id\":\"%04x\",\"channel\":%u,"
              "\"width\":%d,\"stbc\":%s,\"ldpc\":%s,\"mute\":%s,\"txpwr_qdb\":%d,\"qlen\":%d,\"state\":\"%s\",\"id_from\":\"%s\","
              "\"id_saved\":%s,\"retry\":%u,\"aifs\":%d,\"cw\":%d,\"fast_edca\":%d,\"fast_ack\":%s,\"ear\":\"%s\"%s}\n",
              ad->chip_name(), format_adapter_spec(spec).c_str(), o.role, o.link_id, o.channel,
              o.narrow ? 10 : 20, ad->stbc() ? "true" : "false", ldpc ? "true" : "false", o.mute ? "true" : "false", o.txpwr_qdb.value_or(0), qlen, o.state.c_str(),
              id_from, id_saved ? "true" : "false", o.retry, ad->be_access() ? o.aifs_us : -1, ad->be_access() ? o.cw : -1,
              ad->be_access() ? o.fast_edca : -1, o.fast_ack ? "true" : "false", ear ? format_adapter_spec(ear_spec).c_str() : "",
              o.role == 0 ? (",\"cap\":" + mode_json(o.mode)).c_str() : "");  // D39: a camera's mode

  LinkConfig lc;
  lc.link_id = o.link_id;
  lc.role = o.role;
  lc.epoch = epoch;
  lc.mode = o.role == 0 ? o.mode : o.narrow ? NOW_MODE_10MHZ : 0;
  lc.psk = psk;
  lc.ctl_nonce = draw_epoch();  // random, never 0 (D29)
  State st(lc);
  std::atomic<int> exit_code{0};

  // Reader: the control socket and the tunnel -> stream queues; a full
  // control queue drops its oldest (D5). The sender reads video itself (D42).
  st.wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (st.wake_fd < 0) {
    std::fprintf(stderr, "eventfd: %s\n", std::strerror(errno));
    return 1;
  }
  const CloseFd wake_close{st.wake_fd};
  // The inputs were opened before the radio came up: whatever waited in
  // the kernel meanwhile has an age no deadline saw (D5). Drop it once,
  // bounded (the kernel holds a bounded queue per socket and interface),
  // before the reader and the sender read them.
  {
    std::vector<uint8_t> buf(kMaxPayload + 1);
    auto drain = [&](auto got_one) {
      uint64_t stale = 0;
      while (stale < 4096 && got_one()) stale++;
      std::lock_guard<std::mutex> lk(st.mu);
      st.in_stale += stale;
    };
    for (DgramIn& d : in)
      if (d.fd() >= 0) drain([&] { return d.recv(buf.data(), buf.size()) >= 0; });
    if (tun_fd >= 0) drain([&] { return read(tun_fd, buf.data(), buf.size()) >= 0; });
  }
  DgramIn& vin = in[size_t(Stream::Video)];
  DgramIn& cin = in[size_t(Stream::Control)];
  std::thread reader;
  if (cin.fd() >= 0 || tun_fd >= 0) reader = std::thread([&] {
    std::vector<uint8_t> buf(kMaxPayload + 1);
    pollfd p[2];
    nfds_t n = 0;
    if (cin.fd() >= 0) p[n++] = {cin.fd(), POLLIN, 0};
    // The tunnel (D32): its own poll entry, last. Its two caps queue, then
    // drop: [0] bulk, [1] port 14550.
    const nfds_t tun_i = n;
    if (tun_fd >= 0) p[n++] = {tun_fd, POLLIN, 0};
    // D38: with --tun-udp the app's datagram becomes the packet wbn0 would
    // have read (MSG_TRUNC: an oversize one stays oversize, not cut short).
    auto tun_read = [&](uint8_t* b, size_t cap) -> long {
      if (!o.tun_udp) return read(tun_fd, b, cap);
      for (;;) {
        sockaddr_in from{};
        socklen_t fl = sizeof from;
        const long n = recvfrom(tun_fd, b + kUdpWrap, cap - kUdpWrap, MSG_TRUNC, reinterpret_cast<sockaddr*>(&from), &fl);
        if (n < 0) return n;
        const uint16_t port = ntohs(from.sin_port);
        if (!tun_app_port) tun_app_port = port;  // the reader is the only writer
        else if (tun_app_port != port) {
          std::lock_guard<std::mutex> lk(st.mu);
          st.in_bad++;  // not the app's
          continue;
        }
        udp_wrap(b, size_t(n));
        return n + long(kUdpWrap);
      }
    };
    Shaper cap[2] = {Shaper(kTunCapBps, kTunBurst), Shaper(kTelemetryCapBps, kTunBurst)};
    auto to_link = [&](Stream s, std::vector<uint8_t> pk, uint64_t t) {
      std::lock_guard<std::mutex> lk(st.mu);
      st.tun.tx_pkts++;
      st.tun.tx_bytes += pk.size();
      st.link.push(s, std::move(pk), t / 1000);
      st.wake();
    };
    auto release = [&](uint64_t t) {
      for (Shaper& sh : cap) sh.release(t, [&](std::vector<uint8_t> pk) { to_link(Stream::Control, std::move(pk), t); });
    };
    while (!stop) {
      // Wake for the next held packet's turn, or every 100 ms.
      int wait_ms = 100;
      const uint64_t t0 = now_us();
      for (const Shaper& sh : cap)
        if (const uint64_t due = sh.due_us()) wait_ms = std::min<int>(wait_ms, due > t0 ? int((due - t0 + 999) / 1000) : 0);
      const int pr = poll(p, n, wait_ms);
      const uint64_t t = now_us();
      // An entry in error without POLLIN (wbn0 deleted: POLLERR on every
      // poll) would spin this thread: drop it from the poll, once, loudly.
      // --tun-udp's socket reads a pending error (POLLERR alone) away instead.
      for (nfds_t i = 0; pr > 0 && i < n; i++) {
        const short bad = p[i].revents & (POLLERR | POLLHUP | POLLNVAL);
        if (!bad || (p[i].revents & POLLIN) || (i == tun_i && o.tun_udp && bad == POLLERR)) continue;
        std::fprintf(stderr, "now_link: %s fd in error (revents 0x%x), no longer read\n",
                     i == tun_i && tun_fd >= 0 ? "tunnel" : "control-in", unsigned(p[i].revents));
        p[i].fd = -1, p[i].revents = 0;
      }
      if (pr > 0 && tun_fd >= 0 && (p[tun_i].revents & (o.tun_udp ? POLLIN | POLLERR : POLLIN))) {
        long len;
        while ((len = tun_read(buf.data(), buf.size())) > 0) {
          const TunPath path = classify(buf.data(), size_t(len), o.role == 1);
          const bool tel = path == TunPath::Telemetry;
          if (size_t(len) > kTunMtu || path == TunPath::Multicast) {  // wbn0's MTU, --tun-udp's too (D32)
            std::lock_guard<std::mutex> lk(st.mu);
            (size_t(len) > kTunMtu ? st.in_bad : st.tun.drop_mcast)++;
            continue;
          }
          std::vector<uint8_t> pk(buf.begin(), buf.begin() + len);
          if (path == TunPath::Rc) {  // newest wins; bounded by its size and pace
            to_link(Stream::Rc, std::move(pk), t);
          } else if (!cap[tel].push(std::move(pk))) {  // the cap's queue is full
            std::lock_guard<std::mutex> lk(st.mu);
            (tel ? st.tun.drop_tel : st.tun.drop_cap)++;
          }
        }
      }
      if (cap[0].held() || cap[1].held()) release(t);
      if (pr <= 0 || cin.fd() < 0 || !(p[0].revents & POLLIN)) continue;
      long len;
      while ((len = cin.recv(buf.data(), buf.size())) >= 0) {
        std::lock_guard<std::mutex> lk(st.mu);
        if (len == 0 || size_t(len) > kMaxControl) {  // WIRE §4
          st.in_bad++;
          continue;
        }
        st.link.push(Stream::Control, std::vector<uint8_t>(buf.begin(), buf.begin() + len), now_us() / 1000);
        st.wake();
      }
    }
  });

  // Sender: receipts on their timer, then whatever Link::next() hands over.
  std::thread sender([&] {
    uint64_t next_rcpt = now_us();
    auto send = [&](uint8_t mcs, const std::vector<uint8_t>& f) { return ad->send(ht(mcs), f.data(), f.size()); };
    Handover h[kUsbAggMax];  // D41: one USB transfer's worth
    uint64_t last_rcpt_tx = 0, txr_acked = 0, txr_failed = 0;
    bool usr1_muted = false;
    // D42: venc's datagrams, read here before each pop while the video queue
    // has room. D37: a full queue leaves the rest in the kernel (the hold)
    // until a pop makes room; the time held is charged at the next look.
    std::vector<uint8_t> vbuf(kMaxPayload + 1);
    uint64_t held_since = 0;  // 0: not holding
    auto ingest = [&] {
      if (vin.fd() < 0) return;
      long len = DgramIn::kNone;
      bool full, got = false;
      {
        std::lock_guard<std::mutex> lk(st.mu);
        const uint64_t t = now_us();
        while (!(full = st.link.queues().video_full()) && (len = vin.recv(vbuf.data(), vbuf.size())) >= 0) {
          if (len == 0 || size_t(len) > kMaxPayload) {  // WIRE §4
            st.in_bad++;
            continue;
          }
          st.link.push(Stream::Video, std::vector<uint8_t>(vbuf.begin(), vbuf.begin() + len), t / 1000);
          got = true;
        }
        if (held_since) st.in_held_us += t - held_since;
        held_since = full ? t : 0;
      }
      // D37: emptied, the radio kept up with what venc sent. A frame's last
      // datagram often fills the queue and ends the loop on the hold, so
      // look at the socket then too.
      pollfd e{vin.fd(), POLLIN, 0};
      if (got && (len == DgramIn::kNone || (full && ::poll(&e, 1, 0) == 0)))
        st.in_drains.fetch_add(1, std::memory_order_relaxed);
    };
    // Sleep up to `us`, until st.wake(), or, with `video`, until venc sends.
    auto idle = [&](bool video, uint64_t us) {
      pollfd p[2] = {{st.wake_fd, POLLIN, 0}, {video ? vin.fd() : -1, POLLIN, 0}};
      const timespec ts{time_t(us / 1000000), long(us % 1000000) * 1000};
      if (ppoll(p, 2, &ts, nullptr) > 0 && (p[0].revents & POLLIN)) {
        uint64_t v;
        (void)!read(st.wake_fd, &v, sizeof v);
      }
    };
    while (!stop) {
      ingest();
      const uint64_t now = now_us();
      if (o.mute_usr1 && bool(now_link_receipts_off) != usr1_muted) {
        usr1_muted = !usr1_muted;
        lines.print("{\"ev\":\"mute\",\"on\":%s,\"t_us\":%" PRIu64 "}\n", usr1_muted ? "true" : "false", now);
      }
      if (const int w = owner.load(std::memory_order_relaxed); w == kScanReq || w == kScan) {  // D31: TX muted
        next_rcpt = now + kReceiptIntervalUs;
        idle(false, 5000);
        continue;
      }
      if (o.view_only()) {  // the one gate: whatever was queued is never handed to the radio
        idle(false, 20000);
        continue;
      }
      if (now >= next_rcpt) {
        if (o.role == 0) {  // a camera: the chip's reports since the last tick, for the early link-down (sender.h)
          const Adapter::Counters rc = ad->counters();
          const uint64_t acked = rc.txr_acked - txr_acked, failed = rc.txr_retry_drops + rc.txr_expired - txr_failed;
          txr_acked = rc.txr_acked;
          txr_failed += failed;
          std::lock_guard<std::mutex> lk(st.mu);
          st.link.on_tx_reports(uint32_t(acked), uint32_t(failed), now / 1000);
        }
        if (o.mute || usr1_muted) {  // the return path fails by design
          next_rcpt = now + kReceiptIntervalUs;
          continue;
        }
        std::vector<uint8_t> f;
        uint8_t mcs;
        {
          std::lock_guard<std::mutex> lk(st.mu);
          int8_t dbm = 0;  // WIRE §5: a ground's
          if (o.role == 1 && st.rssi_n > st.rcpt_rssi_n)
            dbm = int8_t(std::clamp<int64_t>((st.rssi_sum - st.rcpt_rssi_sum) / int64_t(st.rssi_n - st.rcpt_rssi_n), -127, -1));
          st.rcpt_rssi_sum = st.rssi_sum, st.rcpt_rssi_n = st.rssi_n;
          f = st.link.receipt_frame(dbm);
          mcs = st.link.floor_mcs();  // a ground's follows the camera's mode (D44)
        }
        const bool ok = send(mcs, f);  // D16
        {
          std::lock_guard<std::mutex> lk(st.mu);
          st.rcpt_send_fail += !ok;
          if (last_rcpt_tx) st.sec_rcpt_tx_gap_max_us = std::max(st.sec_rcpt_tx_gap_max_us, now - last_rcpt_tx);
        }
        last_rcpt_tx = now;
        next_rcpt += kReceiptIntervalUs;
        if (next_rcpt < now) next_rcpt = now + kReceiptIntervalUs;
        continue;
      }
      Link::Next n;
      size_t k = 0;
      {
        std::unique_lock<std::mutex> lk(st.mu);
        n = st.link.next(now / 1000, &h[0]);
        k = n == Link::Next::Frame;
        // D41: video already queued behind a video frame rides the same USB
        // transfer, never waited for. With one `now`, next() hands out commands,
        // RC and control first, so what follows video is video. A Wrap here
        // ends the batch and comes back on the next call (the counter stays spent).
        while (ad->usb_agg() && k && k < kUsbAggMax && h[0].stream == Stream::Video &&
               st.link.next(now / 1000, &h[k]) == Link::Next::Frame)
          k++;
        if (n == Link::Next::None) {
          // Nothing to send: sleep to the next receipt, or until venc,
          // a push or a receipt wakes us.
          uint64_t wait = next_rcpt > now ? next_rcpt - now : 50;
          // RC waits out its interval; a command's next repeat (D32, D39).
          for (const uint64_t due : {st.link.rc_due_ms(now / 1000), st.link.cmd_due_ms(now / 1000)})
            if (due) wait = std::min(wait, due * 1000 > now ? due * 1000 - now : 50);
          const bool video = !st.link.queues().video_full();
          lk.unlock();
          idle(video, wait);
          continue;
        }
      }
      if (n == Link::Next::Wrap) {
        logger->error("frame counter would wrap; exiting for a restart (WIRE §3)");
        exit_code = 5;
        stop = true;
        break;
      }
      {
        Adapter::Tx f[kUsbAggMax];
        for (size_t i = 0; i < k; i++) {
          f[i] = {ht(h[i].mcs), h[i].mpdu.data(), h[i].mpdu.size()};
          f[i].mode.ldpc = ldpc && h[i].stream == Stream::Video && h[i].mpdu.size() >= kLdpcMinMpdu;
        }
        const uint64_t t_send = now_us();
        const size_t ok = ad->send_batch(f, k);
        const uint64_t send_us = now_us() - t_send;  // the batch's: each of its frames waited all of it
        std::lock_guard<std::mutex> lk(st.mu);
        for (size_t i = 0; i < k; i++) {
          if (h[i].stream == Stream::Video) {
            st.sec_video_wait_max_ms = std::max<uint64_t>(st.sec_video_wait_max_ms, h[i].age_ms);
            st.sec_video_send_max_us = std::max(st.sec_video_send_max_us, send_us);
          }
          st.sent[size_t(h[i].stream)]++;
          st.blind += h[i].blind;
        }
        st.send_fail += k - ok;
      }
    }
  });

  // Main: receive, deliver, state capacity, print.
  uint64_t next_sec = now_us() + 1000000, next_stmt = now_us() + kStatementIntervalUs;
  Statement stmt;
  uint32_t sec_n = 0;
  HealthSample hs_prev;
  // The link's state, for every report; call with st.mu held. A camera another
  // ground is linked to says it hears "the ground": not a view-only one.
  auto statement = [&](uint64_t now) {
    Statement s = st.link.statement(now / 1000);
    if (o.view_only()) s.link_up = false;
    return s;
  };
  // The health sample as the counters stand now; call with st.mu held.
  auto sample = [&](bool link_up, const Adapter::Counters& rc) {
    const Link& l = st.link;
    const QueueStats& qs = st.link.queues().stats();
    HealthSample hs;
    hs.link_up = link_up;
    hs.view_only = o.view_only();
    hs.delivered = st.judged_delivered;
    hs.lost = st.judged_lost;
    hs.txr_n = rc.txr_n;
    hs.txr_airings = rc.txr_airings;
    hs.txr_retry_drops = rc.txr_retry_drops;
    hs.txr_expired = rc.txr_expired;
    if (!o.view_only()) {  // what is fed to a view-only ground is dropped by design
      hs.expired_video = qs.expired[1];
      hs.overflow_video = qs.overflow[1];
      hs.video_in = qs.queued[1];
    }
    hs.drains = st.in_drains.load(std::memory_order_relaxed);
    hs.rx_highest = o.role == 1 ? st.heard_count.highest(l.receiver()) : l.receiver().highest();
    hs.rx_unique = o.role == 1 ? st.heard_count.unique(l.receiver()) : l.receiver().unique();
    hs.rcpt_n = st.rcpt_heard;
    hs.rx_video = st.rx_delivered[1];
    hs.rssi_sum = st.rssi_sum;
    hs.rssi_n = st.rssi_n;
    hs.rcpt_gap_max_ms = uint32_t(st.sec_rcpt_gap_max_us / 1000);
    // View only: receipts that stopped do not bring the link down, so their gap counts while it lasts.
    if (const uint64_t t = now_us(); o.view_only() && st.last_rcpt_us && t > st.last_rcpt_us)
      hs.rcpt_gap_max_ms = std::max(hs.rcpt_gap_max_ms, uint32_t((t - st.last_rcpt_us) / 1000));
    return hs;
  };
  // The tunnel and RC counters as they stand; call with st.mu held.
  struct TunRc : State::TunCounters {
    uint64_t rc_queued, rc_replaced, rc_expired, rc_sent, rc_delivered, rc_lost, rc_gap_ms;
  };
  auto tun_rc = [&]() {
    const QueueStats& qs = st.link.queues().stats();
    const Receiver& r = st.link.receiver();
    return TunRc{st.tun, qs.queued[2], qs.overflow[2], qs.expired[2], st.sent[2], r.rc_delivered(), r.rc_lost(),
                 st.rc_gap_ms};
  };
  const uint64_t t0 = now_us();
  uint64_t next_live = t0 + kLiveIntervalUs;
  LiveRates rates;  // a ground's, /live's per_s
  std::string verdict = "\"v\":\"down\",\"r\":[]";
  // D29: the control status (health.h), judged once a second from the
  // control delivered and tags failed since the second before.
  const char* ctl_status = control_status(psk.has_value(), false, false, false, 0, 0, UINT64_MAX);
  uint64_t ctl_ok_prev = 0, ctl_bad_prev = 0, ctl_ok_sec = 0;  // ctl_ok_sec: the last second with control delivered
  RxFrame fr;
  // Received video goes through the venc FEC filter (D3): this thread only.
  FecFilter fec([&out](const uint8_t* p, size_t n) { out[1].send(p, n); });
  fec.hold_l = ear != nullptr;
  // D31: the scan (src/scan.h) runs on this thread; the radio calls are here.
  Scan scan;
  SyncedJump jump;  // D32, below
  // The health reasons for a retune by design (scan, jump): this second's and the last's.
  uint32_t moved_this_sec = 0, moved_last_sec = 0;
  // Busy airtime. The scan's dwells say which engine answered (/scan
  // busy_src). On the ground's home channel, while nothing else owns the
  // radio, kBusyWindowUs windows back to back; each second's mean is /live's
  // bp (-1: no reading) and bt whether this radio sent in them. Not on a
  // camera: arming and reading take the TX mutex, which lengthened the
  // longest video send from 2.7 to 10 ms (bench 2026-11-22), and a sender's
  // CLM reads low anyway.
  // A requested scan waits for the home window to finish: on the Jaguar1/2
  // map a trigger mid-window does not restart it (devourer BusyWindow.h), so
  // the first dwell's arm would read nothing, or the home window's figure.
  constexpr uint32_t kBusyWindowUs = 200000;
  const bool busy_ok = o.role == 1 && ad->busy_src();  // the ground, on a chip with a busy engine
  uint64_t busy_retry = 0;  // after a failed arm: not before this
  uint32_t busy_sum = 0, busy_n = 0;
  bool busy_tx = false;
  int bp = -1, bt = 0;
  auto busy_tick = [&](uint64_t now) {
    const int ow = owner.load(std::memory_order_relaxed);
    if (!busy_ok || ow == kScan) return;  // the scan reads its own windows
    if (ad->busy_elapsed(now)) {  // spoiled (none) if a jump retuned in it
      if (const auto b = ad->read_busy()) {
        busy_sum += b->pct;
        busy_n++;
        busy_tx |= b->own_tx;
      }
    }
    if (ad->busy_armed() || ow != kIdle || now < busy_retry) return;  // a request: finish the window, arm no new one
    if (!ad->arm_busy(kBusyWindowUs)) busy_retry = now + kBusyWindowUs;  // a failed arm: back off
  };
  auto scan_json = [&](bool done) {  // without the closing brace: the log line adds fields
    std::string j = std::string("{\"state\":\"") + (done ? "done\"" : "scanning\"");
    if (!done) j += ",\"ch\":" + std::to_string(scan.channel()) + ",\"i\":" + std::to_string(scan.index());
    j += "," + chs + ",\"n\":" + std::to_string(scan.dwells()) + ",\"retune_max_us\":" + std::to_string(scan.retune_max_us()) + ",\"hits\":[";
    char b[240];
    const auto rows = scan.rows();
    for (size_t k = 0; k < rows.size(); k++) {
      const Scan::Heard& e = rows[k].best;
      std::string also;
      for (uint8_t c : rows[k].also) also += (also.empty() ? "" : ",") + std::to_string(c);
      const KeyMatch hit_km = key_match(psk, e.h.nonce, e.h.key_check);
      const char* why = view_only_why(holds_other_ground(e.h.heard_ago, e.h.peer_epoch, epoch), hit_km);
      std::snprintf(b, sizeof b, "%s{\"ch\":%u,\"width\":%d,\"id\":\"%04x\",\"rssi\":%d,\"n\":%u,\"ago\":%u,\"key\":%s,\"km\":\"%s\",\"view_only_why\":\"%s\",\"also\":[%s]}",
                    k ? "," : "", e.ch, e.narrow ? 10 : 20, e.h.link_id, e.rssi(), e.n, e.h.heard_ago, e.h.nonce ? "true" : "false",
                    key_match_name(hit_km), why, also.c_str());
      j += b;
    }
    j += "],\"fail\":[";
    for (size_t k = 0; k < scan.refused().size(); k++) j += (k ? "," : "") + std::to_string(scan.refused()[k]);
    j += "],\"seq\":" + std::to_string(scan.seq()) + ",\"dwell_ms\":" + std::to_string((Scan::kDwellUs - Scan::kSettleUs) / 1000);
    const char* src = ad->busy_src();
    j += std::string(",\"occ_rx\":\"") + (ad->rx_sees_all() ? "all" : "group") + "\",\"busy_src\":" +
         (src ? std::string("\"") + src + "\"" : std::string("null")) + ",\"occ\":[";
    for (size_t k = 0; k < scan.occ().size(); k++) {
      const Scan::Occ& e = scan.occ()[k];
      j += std::string(k ? "," : "") + "{\"ch\":" + std::to_string(e.ch) + ",\"frames\":" + std::to_string(e.frames) +
           ",\"rssi_max\":" + (e.frames ? std::to_string(e.rssi_max) : "null") +
           ",\"busy_pct\":" + (e.busy ? std::to_string(*e.busy) : "null") + ",\"busy_ms\":" + std::to_string(e.busy_us / 1000) + "}";
    }
    return j + "]";
  };
  auto tune = [&](const Scan::Tune& t) {
    const uint64_t t0 = now_us();
    std::string e;
    const bool ok = ad->retune(t.ch, t.narrow, t.full, &e);
    if (!ok) logger->warn("scan: channel {} refused: {}", t.ch, e);
    const uint64_t t1 = now_us();
    scan.tuned(ok, t1, t1 - t0);
    if (ok && scan.running()) {  // the dwell's occupancy, read in scan_tick when it ends
      ad->occ_reset(t1 + Scan::kSettleUs);
      ad->arm_busy(uint32_t(Scan::kDwellUs - Scan::kSettleUs));  // armed after the tune: done before the dwell ends
    }
    return ok;
  };
  // Home is the one channel that must work: without it, exit for a restart.
  auto home_failed = [&](const std::string& why) {
    logger->error("cannot return to channel {} ({}); exiting for a restart", o.channel, why);
    exit_code = 2;
    stop = true;
  };
  auto scan_tick = [&] {
    if (owner.load(std::memory_order_relaxed) == kScanReq) {
      if (ad->busy_armed()) return;  // the home window first (above)
      const Scan::Tune first = scan.start(now_us(), o.channel, o.narrow, ad->has_narrow());
      owner = kScan;
      ad->set_scan(true);
      http.publish_scan(scan_json(false) + "}");  // before the first tune: up to 0.85 s on an MT7612U
      tune(first);
      moved_this_sec |= kHealthScan;
      return;
    }
    const uint64_t now = now_us();
    if (scan.dwell_over(now)) {
      const Adapter::Occ c = ad->occ();
      const auto b = ad->read_busy();  // none if the dwell's arm failed
      scan.occupancy(c.frames, c.rssi_max, b ? std::optional<uint8_t>(b->pct) : std::nullopt, b ? b->window_us : 0);
    }
    const auto t = scan.next(now);
    if (!t) return;
    moved_this_sec |= kHealthScan;
    if (scan.running()) {
      tune(*t);
      http.publish_scan(scan_json(false) + "}");
      return;
    }
    if (!tune(*t)) home_failed("the scan's way home");
    ad->set_scan(false);
    owner = kIdle;
    const std::string j = scan_json(true);
    http.publish_scan(j + "}");
    std::string raw;  // every channel's own figures, for the one-row rule's evidence
    char b[96];
    for (const Scan::Heard& e : scan.heard()) {
      std::snprintf(b, sizeof b, "%s{\"ch\":%u,\"width\":%d,\"id\":\"%04x\",\"rssi\":%d,\"n\":%u}", raw.empty() ? "" : ",", e.ch, e.narrow ? 10 : 20,
                    e.h.link_id, e.rssi(), e.n);
      raw += b;
    }
    lines.print("{\"ev\":\"scan\",\"ms\":%" PRIu64 ",%s,\"heard\":[%s]}\n", (now_us() - scan.started_us()) / 1000, j.c_str() + 1,
                raw.c_str());
  };
  // D32: the synced jump, on this thread too (src/jump.h); the files and the
  // radio calls are here. The revert target is always o.channel, the stored one.
  auto jump_log = [&](const char* what, uint8_t ch, uint64_t took_us = 0) {
    const auto m = jump.mode();
    lines.print("{\"ev\":\"jump\",\"what\":\"%s\",\"ch\":%u,\"home\":%u%s%s}\n", what, ch, o.channel, m ? (",\"cap\":" + mode_json(*m)).c_str() : "",
                took_us ? (",\"ms\":" + std::to_string(took_us / 1000)).c_str() : "");
  };
  // The ear follows the link's channel (a jump, its revert): an RX retune, it
  // never sends. Refused: it would listen on the wrong channel, so it goes.
  uint8_t mode_was = 0;  // a ground's: its camera's mode before a change of width, for the way back
  uint8_t ear_ch = o.channel;
  bool ear_lost = false;
  auto ear_tune = [&](uint8_t ch, bool narrow) {
    std::string e;
    if (!ear || (ch == ear_ch && narrow == ear->narrow())) return;
    if (ear->retune(ch, narrow, false, &e)) ear_ch = ch;
    else ear_lost = true, logger->error("ear: channel {} refused: {}", ch, e);
  };
  // One that is lost is closed, and one that /ear asks for opened, on a thread of its own: either takes seconds on a
  // bad day, and the link goes on meanwhile. One at a time.
  std::future<std::unique_ptr<Adapter>> ear_work;
  std::atomic<bool> ear_stop{false};
  auto ear_log = [&](const char* what) {
    lines.print("{\"ev\":\"ear\",\"what\":\"%s\",\"adapter\":\"%s\"}\n", what, format_adapter_spec(ear_spec).c_str());
  };
  // The link's side of a width: a camera's mode is its own, a ground takes the camera's rates there.
  auto use_mode = [&](uint8_t m) {
    std::lock_guard<std::mutex> lk(st.mu);
    if (o.role == 0) st.link.set_mode(m);
    else st.link.expect_mode(m);
  };
  auto go_home = [&] {
    std::string e;
    if (!ad->retune(o.channel, o.narrow, true, &e)) home_failed(e);
    ear_tune(o.channel, o.narrow);
    narrow_now = o.narrow;
    scan.tuned(true, now_us(), 0);  // what came before the retune is the other channel's, or the other width's
    if (jump.mode()) use_mode(o.role == 0 ? o.mode : mode_was);
  };
  auto width_state = [&](const char* s) {
    if (jump.mode()) wc.state = s;
  };
  auto jump_tick = [&](uint64_t now) {
    const bool req = owner.load(std::memory_order_relaxed) == kJumpReq;
    bool up = false, keyed = false;
    if (req) {
      std::lock_guard<std::mutex> lk(st.mu);
      up = st.link.sender().link_up(now / 1000);
      keyed = st.link.keyed();
    }
    if (req) {  // the page's jump (ground): checked again here, where the link is
      const uint8_t ch = uint8_t(jump_to.load());
      if (up && keyed && ch != o.channel && jump.announce(ch, now)) {
        owner = kJump;
        {
          std::lock_guard<std::mutex> lk(st.mu);
          st.link.announce_jump(ch, jump.deadline_us() / 1000);
          st.wake();
        }
        jump_log("announce", ch);
      } else {
        owner = kIdle;
        jump_log("refused", ch);
      }
    }
    switch (jump.tick(now)) {
      case SyncedJump::Act::Retune: {
        std::string e;
        const auto m = jump.mode();  // to a mode of the other width: the channel stays
        const bool narrow = m ? mode_narrow(*m) : o.narrow;
        if (m && o.role == 1) {
          std::lock_guard<std::mutex> lk(st.mu);
          mode_was = st.link.peer_mode();
        }
        const uint64_t t0 = now_us();
        const bool ok = ad->retune(jump.channel(), narrow, true, &e);
        const uint64_t took = now_us() - t0;
        if (!ok) logger->warn("jump: channel {} at {} MHz refused: {}", jump.channel(), narrow ? 10 : 20, e);
        jump_log(ok ? "retune" : "refused", jump.channel(), took);
        width_state(ok ? "trial" : "reverted");
        if (ok) ear_tune(jump.channel(), narrow), narrow_now = narrow;  // before the trial's clock starts
        if (ok && m) use_mode(*m);
        scan.tuned(true, now_us(), 0);  // as in go_home
        jump.retuned(ok, now_us());
        if (!ok) go_home();
        break;
      }
      case SyncedJump::Act::Commit: {
        std::string e;
        if (const auto m = jump.mode()) {  // a camera keeps the mode, a ground the width
          if (o.role == 0 ? write_mode(o.state, *m, &e) : write_width(o.state, mode_narrow(*m), &e)) {
            o.narrow = mode_narrow(*m);
            if (o.role == 0) o.mode = *m;
            width_state("kept");
            jump_log("commit", o.channel);
            break;
          }
        } else if (write_channel(o.state, jump.channel(), &e)) {
          o.channel = jump.channel();  // the new home, also for a scan
          home_ch = o.channel;
          jump_log("commit", o.channel);
          break;
        }
        // Not kept: never run on a channel a restart forgets.
        logger->error("jump: channel {} cannot be kept ({}); going back", jump.channel(), e);
        [[fallthrough]];
      }
      case SyncedJump::Act::Revert:
        go_home();
        width_state("reverted");
        jump_log("revert", jump.channel());
        break;
      case SyncedJump::Act::None:
        break;
    }
    changing = jump.state() != SyncedJump::State::Idle;
    if (changing) moved_this_sec |= kHealthJump;
    else if (owner.load(std::memory_order_relaxed) == kJump) owner = kIdle;
  };
  // D39: the page's mode (ground). The MODE command repeats for the jump's
  // announce window; the camera's link headers then say what it took. It
  // holds nothing: a jump or a scan asked for meanwhile takes over.
  // D39: a camera's new mode, kept and logged, after the lock (write_mode's
  // fsync blocks once per change). Not kept, it holds until a restart.
  auto keep_mode = [&](uint8_t m) {
    std::string e;
    o.mode = m;
    if (!write_mode(o.state, m, &e)) logger->error("mode: {}/cap cannot be kept ({})", o.state, e);
    lines.print("{\"ev\":\"mode\",\"what\":\"set\",\"cap\":%s}\n", mode_json(m).c_str());
  };
  // D46, under st.mu at the statement tick: a camera in auto closes its
  // window every AutoRule::kWindowMs and sets the rung and probe the rule
  // answers. `set`: they changed; `reset`: the rule started again; the
  // window and the rule's reason, for the log line.
  struct AutoTick {
    bool set = false, reset = false;
    AutoWindow w;
  };
  auto auto_tick = [&](uint64_t now_ms) -> AutoTick {
    AutoTick out;
    const uint64_t c[5] = {st.judged_delivered, st.judged_lost, st.judged_retried, st.sent[0] + st.sent[1], st.rcpt_heard};  // RC is never judged
    if (o.role != 0 || !now_mode_auto(st.link.mode())) {  // the window starts again with auto
      st.auto_rule = AutoRule{};
      st.auto_ms = now_ms;
      std::copy(c, c + 5, st.auto_from);
      return out;
    }
    // Out of auto and back between two ticks: the link starts again on its
    // lowest rung (set_mode), and so does the rule.
    if (st.auto_rule.rung() != st.link.rung() || st.auto_rule.probing() != st.link.probing()) {
      st.auto_rule = AutoRule{};
      out.reset = true;
    }
    AutoWindow& w = out.w;
    w.up = st.link.sender().link_up(now_ms);
    w.delivered = uint32_t(c[0] - st.auto_from[0]);
    w.lost = uint32_t(c[1] - st.auto_from[1]);
    w.retried = uint32_t(c[2] - st.auto_from[2]);
    w.handed = uint32_t(c[3] - st.auto_from[3]);
    w.receipts = uint32_t(c[4] - st.auto_from[4]);
    if (now_ms - st.auto_ms < AutoRule::kWindowMs && !st.auto_rule.cut_short(w)) return out;
    st.auto_ms = now_ms;
    std::copy(c, c + 5, st.auto_from);
    const uint8_t r = st.auto_rule.on_window(w, now_ms);
    const bool p = st.auto_rule.probing();
    out.set = (r != st.link.rung() || p != st.link.probing()) && st.link.set_rung(r, p);
    return out;
  };
  auto mode_tick = [&](uint64_t now) {
    if (owner.load(std::memory_order_relaxed) != kModeReq) return;
    if (o.role == 0) {  // D43: the camera's own page; the ground follows its headers
      owner = kIdle;    // before the read: a /mode after it is the next pass's
      const uint8_t m = uint8_t(mode_to.load());
      bool changed;
      if (jump.state() != SyncedJump::State::Idle) return;  // both ends are changing: that first
      if (mode_narrow(m) != o.narrow) {  // no ground is linked: nobody to change with, so at once
        std::string e;
        if (!ad->retune(o.channel, mode_narrow(m), true, &e)) return home_failed(e);
        narrow_now = o.narrow = mode_narrow(m);
      }
      {
        std::lock_guard<std::mutex> lk(st.mu);
        changed = m != st.link.mode() && st.link.set_mode(m);
      }
      if (changed) keep_mode(m);
      return;
    }
    const uint8_t m = uint8_t(mode_to.load());
    const bool width = mode_narrow(m) != o.narrow;
    bool ok;
    {
      std::lock_guard<std::mutex> lk(st.mu);
      if ((ok = st.link.sender().link_up(now / 1000) && st.link.keyed())) {
        if (width) jump.announce(o.channel, now, m);
        st.link.announce_mode(m, (now + SyncedJump::kAnnounceUs) / 1000);
        st.wake();
      }
    }
    if (width) wc = {wc.n + 1, ok ? "asked" : "refused", m};
    owner = width && ok ? kJump : kIdle;
    lines.print("{\"ev\":\"mode\",\"what\":\"%s\",\"cap\":%s}\n", ok ? "announce" : "refused", mode_json(m).c_str());
  };
  // D51: a SET, after a command still repeating, and with its own repeats to
  // itself: a request is answered, so it must arrive. What the camera made of
  // it comes in its SETTINGS.
  bool set_said = false;
  auto set_tick = [&](uint64_t now) {
    if (owner.load() != kSetReq) return;
    bool ok;
    {
      std::lock_guard<std::mutex> lk(st.mu);
      if (st.link.cmd_due_ms(now / 1000)) return;
      ok = !set_said && st.link.sender().link_up(now / 1000) && st.link.keyed();
      if (ok) {
        st.link.announce_text(set_to, (now + SyncedJump::kAnnounceUs) / 1000);
        st.wake();
      }
    }
    if (!set_said) lines.print("{\"ev\":\"set\",\"what\":\"%s\",\"n\":%u}\n", ok ? "announce" : "refused", set_to[1]);
    if (!(set_said = ok)) owner = kIdle;
  };
  // D51, a camera's: its helper's socket, and the text it last sent. Said at
  // once and every kSettingsUs while the link is up; forgotten when the helper
  // has been quiet for kSettingsKeepUs. Read on the statement tick.
  constexpr uint64_t kSettingsUs = 2000000, kSettingsKeepUs = 12000000, kSettingsSayUs = 150000;
  DgramIn set_in;
  DgramOut set_out(o.role == 0 && psk ? NOW_SET_SOCKET : "");
  if (o.role == 0 && psk && !set_in.bind(NOW_SETTINGS_SOCKET, &err)) logger->warn("camera settings over the link off: {}", err);
  std::string settings;           // a camera's helper's, a ground's camera's
  uint64_t settings_us = 0;       // when it came; 0: none
  uint64_t settings_next_us = 0;  // a camera's next SETTINGS
  uint64_t set_from = 0;          // the last SET taken: the ground's epoch and the request number
  uint64_t jumped_us = 0;         // a jump was last under way (link_lost)
  constexpr uint64_t kAloneUs = 5000000;  // a fade is over by then, and a restarted camera linked again
  uint64_t linked_us = now_us();  // the link was last up, or a jump under way (alone)
  auto settings_tick = [&](uint64_t now) {
    uint8_t b[kSettingsTextMax + 1];
    for (long n; set_in.fd() >= 0 && (n = set_in.recv(b, sizeof b)) >= 0;) {
      const std::string s(reinterpret_cast<char*>(b), std::min(size_t(n), sizeof b));
      if (s.size() > kSettingsTextMax || !settings_text_ok(s)) continue;
      if (s != settings) settings_next_us = 0;
      settings = s, settings_us = now;
    }
    if (!settings_us || now - settings_us > kSettingsKeepUs || now < settings_next_us) return;
    std::lock_guard<std::mutex> lk(st.mu);
    if (!st.link.sender().link_up(now / 1000) || !st.link.keyed()) return;
    std::vector<uint8_t> p{kCmdSettings};
    p.insert(p.end(), settings.begin(), settings.end());
    st.link.announce_text(std::move(p), (now + kSettingsSayUs) / 1000);
    st.wake();
    settings_next_us = now + kSettingsUs;
  };
  // What the radio queued before this loop is stale: the RTL8812EU hands up
  // frames it buffered during InitWrite, about 1.2 s older than the live
  // stream behind them (BENCH 2026-11-22). Dropped once and counted, as the
  // inputs' stale drain (D5). They come in one batch with the first USB reads,
  // which can be later than this (BENCH 2026-12-31): so what an adapter hands
  // up within 30 ms of its first frame goes too. Not where that first frame
  // comes a second after the start: that is a camera switched on since.
  uint64_t rx_stale = 0;
  struct Start {
    uint64_t at, until = 0;
    bool stale(uint64_t t_us) {
      if (!until) until = t_us < at + 1000000 ? t_us + 30000 : t_us;
      return t_us < until;
    }
  } starts[2] = {{now_us()}, {now_us()}};  // the link's adapter, the ear
  auto drain_rx = [&](Adapter& a, int i) {
    starts[i] = {now_us()};
    RxFrame old;
    for (int n = 0; n < 4096 && a.pop_rx(&old, 0); n++) starts[i].stale(old.t_us), rx_stale++;
  };
  auto take_rx = [&](Adapter& a, int i, RxFrame* f, int wait_ms) {
    while (a.pop_rx(f, wait_ms)) {
      if (!starts[i].stale(f->t_us)) return true;
      rx_stale++;
    }
    return false;
  };
  drain_rx(*ad, 0);
  if (ear) drain_rx(*ear, 1);
  // With an ear, the two queues merge by arrival time (each one's head held
  // here), so only the USB skew between them reorders (Receiver::late).
  RxFrame held[2];
  bool has[2] = {}, from_ear = false;
  auto pop = [&](int wait_ms) {
    from_ear = false;
    if (!ear && has[0]) return fr = std::move(held[0]), has[0] = false, true;  // held when the ear went
    if (!ear) return take_rx(*ad, 0, &fr, wait_ms);
    Adapter* const a[2] = {ad.get(), ear.get()};
    for (int pass = 0; pass < 3; pass++) {
      for (int i = 0; i < 2; i++) has[i] = has[i] || take_rx(*a[i], i, &held[i], 0);
      if (has[0] || has[1]) {
        const int i = has[0] && (!has[1] || held[0].t_us <= held[1].t_us) ? 0 : 1;
        fr = std::move(held[i]);
        has[i] = false;
        from_ear = i == 1;
        return true;
      }
      if (pass == 0) {  // both empty: clear the eventfds, then look once more before waiting on them
        for (Adapter* x : a)
          if (uint64_t n; read(x->rx_fd(), &n, sizeof n) < 0) {}
      } else if (pass == 1) {
        pollfd p[2] = {{a[0]->rx_fd(), POLLIN, 0}, {a[1]->rx_fd(), POLLIN, 0}};
        poll(p, 2, wait_ms);
      }
    }
    return false;
  };
  while (!stop) {
    scan_tick();
    const uint64_t t_pass = now_us();
    jump_tick(t_pass);
    mode_tick(t_pass);
    set_tick(t_pass);
    busy_tick(t_pass);
    const uint64_t wait_us = jump.wait_us(t_pass, scan.wait_us(t_pass, std::min<uint64_t>(20000, fec.due_us(t_pass))));
    bool got = pop(int((wait_us + 999) / 1000));
    const uint64_t heard_us = got ? fr.t_us : UINT64_MAX;  // no frame: both queues are empty
    // The scan's, not the Link's. The ear stays home: its frames go on to the Link.
    if (got && !from_ear && scan.take(fr.t_us, fr.mpdu.data(), fr.mpdu.size(), fr.rssi_dbm)) got = false;
    if (got) {
      Verdict v;
      uint8_t armed = 0;  // D32: the channel a JUMP armed, logged after the lock
      std::vector<uint8_t> set_req;     // D51: a new SET's request number and text, for the helper after the lock
      std::optional<uint8_t> mode_set;  // D39: the mode a MODE changed to, kept and logged after the lock
      uint32_t acker_top;
      {
        std::lock_guard<std::mutex> lk(st.mu);
        const Link::Rx r = st.link.on_frame(fr.mpdu.data(), fr.mpdu.size(), fr.t_us / 1000, !from_ear);
        v = r.v;
        if (o.role == 1) st.heard_count.on_frame(v, fr.mpdu.data(), fr.mpdu.size(), st.link.receiver());
        acker_top = st.link.receiver().acker_top();
        const Judgement& j = r.j;
        if (v.heard() && !from_ear) {  // the link's adapter: heard and RSSI are the ACKer's
          st.heard++;
          st.rssi_sum += fr.rssi_dbm;
          st.rssi_n++;
        }
        if (v.kind == Verdict::Kind::Receipt) {
          st.wake();  // it may have raised the link
          jump.receipt(fr.t_us, v.receipt.heard_ago);
          if (st.rcpt_heard && v.receipt_seq > st.last_rcpt_seq) {  // not across a peer restart
            st.rcpt_lost += v.receipt_seq - st.last_rcpt_seq - 1;
            const uint64_t gap = fr.t_us - st.last_rcpt_us;
            st.rcpt_late += gap > kReceiptIntervalUs * 3 / 2;
            st.sec_rcpt_gap_max_us = std::max(st.sec_rcpt_gap_max_us, gap);
          }
          st.rcpt_heard++;
          st.last_rcpt_seq = v.receipt_seq;
          st.last_rcpt_us = fr.t_us;
          st.other_ground.on_receipt(fr.t_us, v.receipt.heard_ago, v.receipt.peer_epoch, epoch);
          st.rcpt_rejected += j.rejected;
          if (o.role == 0) {
            std::lock_guard<std::mutex> hl(heard_mu);
            heard.add(v.receipt.heard_dbm);
            heard.delivered += j.delivered, heard.lost += j.lost, heard.retried += j.retried;
          }
          if (j.judged) {
            st.judged_delivered += j.delivered;
            st.judged_lost += j.lost;
            st.judged_retried += j.retried;
          }
        } else if (v.kind == Verdict::Kind::Command) {
          // D32: a JUMP from the ground, authentic (the tag verified); the camera arms.
          // A deadline further out than the ground's countdown is not one it sends.
          if (const auto c = decode_jump(v.payload, v.payload_len);
              c && o.role == 0 && valid_channel(c->ch) && c->ms_left <= SyncedJump::kAnnounceUs / 1000 &&
              jump.heard(c->ch, c->ms_left, fr.t_us))
            armed = c->ch;
          // D39: a MODE from the ground (camera): from the next frame on, its repeats change nothing. One of the
          // other width: both ends at its deadline, as a jump.
          if (const auto m = decode_mode_cmd(v.payload, v.payload_len);
              m && o.role == 0 && m->mode < kNumModes && m->mode != st.link.mode() && jump.state() != SyncedJump::State::Trial) {
            if (mode_narrow(m->mode) == o.narrow) {
              if (jump.state() == SyncedJump::State::Idle || !jump.mode()) st.link.set_mode(m->mode), mode_set = m->mode;
            } else if ((ad->has_narrow() || !mode_narrow(m->mode)) && m->ms_left <= SyncedJump::kAnnounceUs / 1000 &&
                       jump.heard(o.channel, m->ms_left, fr.t_us, m->mode)) {
              armed = o.channel;
            }
          }
          // D51: a SET, once: its repeats have the same ground (epoch) and number. SETTINGS: a ground's /live.
          const std::string text(reinterpret_cast<const char*>(v.payload) + 1, v.payload_len - 1);
          if (o.role == 0 && v.payload[0] == kCmdSet && v.payload_len >= 2 && v.payload_len <= 2 + kSetTextMax && v.payload[1] && setting_ok(text.substr(1))) {
            const uint64_t from = uint64_t(st.link.receiver().peer_epoch()) << 8 | v.payload[1];
            if (from != set_from) set_from = from, set_req.assign(v.payload + 1, v.payload + v.payload_len);
          }
          if (o.role == 1 && v.payload[0] == kCmdSettings && v.payload_len <= 1 + kSettingsTextMax && settings_text_ok(text))
            settings = text, settings_us = fr.t_us;
        } else if (v.kind == Verdict::Kind::Deliver && v.rc) {
          if (st.last_rc_us && fr.t_us > st.last_rc_us)
            st.sec_rc_gap_max_us = std::max(st.sec_rc_gap_max_us, fr.t_us - st.last_rc_us);
          st.last_rc_us = fr.t_us;
        } else if (v.kind == Verdict::Kind::Deliver) {
          st.rx_delivered[v.video ? 1 : 0]++;
        } else if (v.drop == Drop::Duplicate) {
          st.rx_dup++;
        }
      }
      if (armed) jump_log("armed", armed);
      if (mode_set) keep_mode(*mode_set);
      if (!set_req.empty()) set_out.send(set_req.data(), set_req.size());
      // Outside the lock, never blocking (§5.6); the payload lives in `fr`.
      if (v.kind == Verdict::Kind::Deliver) {
        if (v.video) fec.push(v.payload, v.payload_len, fr.t_us, v.counter);
        else if (tun_fd < 0) out[0].send(v.payload, v.payload_len);
        else {
          const uint8_t* pl = v.payload;
          size_t pn = v.payload_len;
          // D38: only the camera's 14550 traffic to this end has a way to the
          // app, once it has sent: anything else is dropped, not a failed write.
          const uint16_t port = tun_app_port;  // 0 without --tun-udp
          if (!o.tun_udp || (port && udp_unwrap(v.payload, v.payload_len, &pl, &pn))) {
            app.sin_port = htons(port);
            const bool ok = (o.tun_udp ? sendto(tun_fd, pl, pn, 0, reinterpret_cast<sockaddr*>(&app), sizeof app)
                                       : write(tun_fd, pl, pn)) == long(pn);
            std::lock_guard<std::mutex> lk(st.mu);
            st.tun.write_fail += !ok;
            st.tun.rx_pkts += ok;
            st.tun.rx_bytes += ok ? pn : 0;
          }
        }
      }
      fec.reach(acker_top);  // an ear's L closes once the ACKing adapter has reached it
    }
    const uint64_t now = now_us();
    fec.tick(now, std::min(heard_us, now));
    if (ad->watchdog()) {
      exit_code = 2;
      stop = true;
    }
    if (ear && (ear_lost || ear->watchdog())) {  // it never sends: a failed RX worker or retune
      logger->error("ear detached; the link runs on");
      ear_log("lost");
      ear_state = kEarBusy;
      ear_lost = false;
      has[1] = false;
      fec.hold_l = false;  // nothing to wait for any more
      ear_work = std::async(std::launch::async, [gone = std::move(ear)]() mutable {
        gone.reset();
        return std::unique_ptr<Adapter>();
      });
    }
    if (ear_state == kEarAsked) {
      ear_state = kEarBusy;
      ear_spec = ear_to;
      const RadioCfg ec = ear_cfg();
      ear_ch = ec.channel;
      ear_work = std::async(std::launch::async, [&ear_stop, &hears_ldpc, &narrow_now, logger, ec, s = ear_spec]() -> std::unique_ptr<Adapter> {
        std::string e;
        try {
          auto a = Adapter::open(s, ec, logger, &e);
          if (a && narrow_now && !a->has_narrow()) e = "no 10 MHz channel, and the link is on one";
          else if (a && !ear_stop && hears_ldpc(*a, &e) && a->bring_up(&e)) return a;
        } catch (const std::exception& x) {
          e = x.what();
        }
        if (!ear_stop) logger->error("ear {}: {}; running without it", format_adapter_spec(s), e);
        return nullptr;
      });
    }
    if (ear_work.valid() && ear_work.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
      const bool opened = (ear = ear_work.get()) != nullptr;
      if (opened) {
        drain_rx(*ear, 1);  // stale, as at the start
        ear_tune(jump.state() == SyncedJump::State::Trial ? jump.channel() : o.channel, narrow_now);  // the link moved meanwhile
        fec.hold_l = true;
        ear_log("on");
      }
      ear_state = opened ? kEarOn : kEarNone;
    }
    if (now >= next_stmt) {
      if (o.role == 0) settings_tick(now);
      next_stmt += kStatementIntervalUs;
      if (next_stmt < now) next_stmt = now + kStatementIntervalUs;
      AutoTick at;  // D46: a new rung or probe, logged after the lock
      unsigned rung = 0, mcs = 0, cap = 0, ret = 0;
      bool probe = false;
      AutoWhy why = AutoWhy::None;
      uint64_t holdoff = 0;
      {
        std::lock_guard<std::mutex> lk(st.mu);
        at = auto_tick(now / 1000);
        rung = st.link.rung() + 1u, mcs = st.link.video_mcs(), cap = st.link.cap_kbps(), probe = st.link.probing();
        why = st.auto_rule.why(), holdoff = st.auto_rule.holdoff_ms();
        if (const uint8_t r = st.auto_rule.return_rung(now / 1000)) ret = r + 1u;
        stmt = statement(now);
      }
      if (at.reset)  // the rule started again (out of auto and back between two ticks)
        lines.print("{\"ev\":\"rung\",\"rung\":%u,\"probe\":%s,\"mcs\":%u,\"cap\":%u,\"why\":\"reset\"}\n", rung, probe ? "true" : "false", mcs,
                    cap);
      if (at.set) {
        // why: what moved it; the window that did (judged delivered, lost and
        // retried, handed to the radio, receipts heard); the climb's hold-off;
        // the rung a fast return climbs back to (0: none).
        const AutoWindow& w = at.w;
        lines.print("{\"ev\":\"rung\",\"rung\":%u,\"probe\":%s,\"mcs\":%u,\"cap\":%u,\"why\":\"%s\",\"link_up\":%s,"
                    "\"delivered\":%u,\"lost\":%u,\"retried\":%u,\"handed\":%u,\"receipts\":%u,\"holdoff_ms\":%" PRIu64 ",\"return\":%u}\n",
                    rung, probe ? "true" : "false", mcs, cap, auto_why_name(why), w.up ? "true" : "false", unsigned(w.delivered),
                    unsigned(w.lost), unsigned(w.retried), unsigned(w.handed), unsigned(w.receipts), holdoff, ret);
      }
      uint8_t b[kStatementLen];
      encode_statement(stmt, b);
      for (auto& so : stmt_out) so.send(b, sizeof b);  // absent or full: that one is missed
    }
    if (now >= next_live) {
      next_live += kLiveIntervalUs;
      if (next_live < now) next_live = now + kLiveIntervalUs;
      // Copied under the lock, formatted after it.
      const Adapter::Counters rc = ad->counters();
      Statement s;
      HealthSample hs;
      uint64_t blind, rcpt_age_ms;
      TunRc u;
      KeyMatch km;
      uint64_t late, ear_only;
      std::string cam;  // D39, D46: the camera's mode on /live (a camera's own, a ground's camera's)
      {
        std::lock_guard<std::mutex> lk(st.mu);
        s = statement(now);
        hs = sample(s.link_up, rc);
        blind = st.blind;
        rcpt_age_ms = st.last_rcpt_us && now > st.last_rcpt_us ? (now - st.last_rcpt_us) / 1000 : 0;
        u = tun_rc();
        km = st.link.peer_key();
        late = st.link.receiver().late();
        ear_only = st.link.receiver().ear_only();
        can_cmd = o.role == 1 && s.link_up && st.link.keyed();
        if (const uint32_t c = o.role == 0 ? st.link.cap_kbps() : st.link.peer_cap_kbps(now / 1000)) cam = ",\"cap\":" + std::to_string(c);
        if (const uint8_t m = o.role == 0 ? st.link.mode() : st.link.peer_mode(); now_mode_auto(m))
          cam += m == NOW_MODE_AUTO60 ? ",\"auto\":true,\"auto60\":true" : ",\"auto\":true";
        // D46: the rung; on a ground its camera's, while its DATA frames come
        if (const uint8_t r = st.link.cam_rung(now / 1000)) cam += ",\"rung\":" + std::to_string(r) + (st.link.cam_probing(now / 1000) ? ",\"probe\":true" : "");
        if (o.role == 1 && st.link.peer_blind(now / 1000)) cam += ",\"blind\":true";
        if (o.role == 1 && st.last_rcpt_us && rcpt_age_ms <= Sender::kUpWindowMs)
          cam += std::string(",\"view_only_why\":\"") + view_only_why(st.other_ground.now(now), km) + "\"";
        if (o.view_only()) cam += ",\"mute\":true";
      }
      if (o.role == 1) {
        rates.add({(now - t0) / 1000, hs.rx_video, fec.parity_pkts, fec.recovered, fec.failed_blocks, hs.rx_highest, hs.rx_unique,
                   hs.rssi_sum, hs.rssi_n});
        if (const std::string r = rates.json(); !r.empty()) cam += ",\"per_s\":" + r;
      }
      if (o.role == 1 && settings_us && now < settings_us + 3 * kSettingsUs) cam += ",\"set\":" + settings_json(settings);
      cam += ",\"txq\":" + std::to_string(ad->txpwr_qdb()) + (power_trial <= 0 ? ",\"txt\":" + std::to_string(power_trial) : "");  // D51
      cam += std::string(",\"width\":") + (narrow_now ? "10" : "20") + ",\"widths\":" + (ad->has_narrow() ? "[20,10]" : "[20]");
      if (wc.n) cam += ",\"width_change\":{\"n\":" + std::to_string(wc.n) + ",\"state\":\"" + wc.state + "\",\"cap\":" + mode_json(wc.mode) + "}";
      if (power_max <= 0) cam += ",\"txm\":" + std::to_string(power_max);  // D52
      if (jump.state() != SyncedJump::State::Idle) jumped_us = now;
      link_lost = !s.link_up && now >= jumped_us + 2000000;  // back home, the link needs a moment
      if (s.link_up || jumped_us == now) linked_us = now;
      alone = now >= linked_us + kAloneUs;
      static const char* const kJumpName[] = {"idle", "armed", "trial"};
      char live[4096];
      const int live_n = std::snprintf(live, sizeof live,
          "{\"t\":%" PRIu64 ",\"up\":%s,%s,\"q\":%u,\"d\":%" PRIu64 ",\"l\":%" PRIu64 ",\"b\":%" PRIu64
          ",\"tn\":%" PRIu64 ",\"ta\":%" PRIu64 ",\"cd\":%" PRIu64 ",\"hd\":%" PRIu64 ",\"rv\":%" PRIu64
          ",\"rh\":%" PRIu64 ",\"ru\":%" PRIu64 ",\"rs\":%" PRId64 ",\"rn\":%" PRIu64 ",\"ra\":%" PRIu64
          ",\"fr\":%" PRIu64 ",\"ff\":%" PRIu64 ",\"fp\":%" PRIu64 ",\"am\":%.2f,\"gm\":%u,\"cs\":\"%s\",\"un\":%d,\"ut\":%" PRIu64 ",\"ur\":%" PRIu64
          ",\"ub\":%" PRIu64 ",\"uc\":%" PRIu64 ",\"ks\":%" PRIu64 ",\"kr\":%" PRIu64 ",\"ke\":%" PRIu64
          ",\"kd\":%" PRIu64 ",\"kl\":%" PRIu64 ",\"kg\":%" PRIu64 ",\"ro\":%u,\"id\":\"%04x\",\"ch\":%u,\"sc\":%d,\"jp\":\"%s\",\"jc\":%u,\"cj\":%d,\"km\":\"%s\",\"bp\":%d,\"bt\":%d,\"ea\":%d,\"eo\":%" PRIu64 ",\"lt\":%" PRIu64 "%s}",
          (now - t0) / 1000, s.link_up ? "true" : "false", verdict.c_str(), s.queue_ms, hs.delivered, hs.lost, blind,
          hs.txr_n, hs.txr_airings, hs.txr_retry_drops + hs.txr_expired, hs.expired_video + hs.overflow_video,
          hs.rx_video, hs.rx_highest, hs.rx_unique, hs.rssi_sum, hs.rssi_n, rcpt_age_ms, fec.recovered,
          fec.failed_blocks, fec.parity_pkts, kHealthAiringsMax,
          kHealthReceiptGapMs, ctl_status, tun_fd >= 0, u.tx_bytes, u.rx_bytes, u.drop_cap, u.drop_tel, u.rc_sent,
          u.rc_replaced, u.rc_expired, u.rc_delivered, u.rc_lost, u.rc_gap_ms, o.role, o.link_id, o.channel,
          scan.running() ? 1 : 0, kJumpName[int(jump.state())], unsigned(jump.channel()), can_cmd ? 1 : 0, key_match_name(km), bp, bt, ear ? 1 : 0, ear_only, late, cam.c_str());
      http.publish_live(live);
      // Whole objects only: a truncated one is not sent (nor is it served whole, but that is the page's).
      if (live_n > 0 && size_t(live_n) < sizeof live) live_out.send(reinterpret_cast<const uint8_t*>(live), size_t(live_n));
    }
    if (now < next_sec) continue;
    next_sec += 1000000;
    sec_n++;
    bp = busy_n ? int(busy_sum / busy_n) : -1;
    bt = busy_tx ? 1 : 0;
    busy_sum = busy_n = 0;
    busy_tx = false;
    // Formatted under the lock, printed after it.
    char line[3584];
    uint8_t report[NOW_REPORT_LEN];
    uint64_t stmt_sent = 0, stmt_missed = 0;
    for (size_t i = 0; i < stmt_out.size(); i++) {
      const auto& so = stmt_out[i];
      stmt_sent += so.sent;
      // D40: on a camera's own socket (the last), no listener or a full queue is not a miss.
      stmt_missed += (o.role == 0 && i + 1 == stmt_out.size() ? 0 : so.absent + so.full) + so.errors;
    }
    {
    std::lock_guard<std::mutex> lk(st.mu);
    Link& l = st.link;
    const QueueStats& qs = l.queues().stats();
    const Statement s = statement(now);  // link_up, queue_ms, capacity: one reading
    const Adapter::Counters rc = ad->counters();
    {
      // The longest gap between RC frames this second, an open one included,
      // once RC has been heard (the freshness a pilot feels, D32).
      if (st.last_rc_us && now > st.last_rc_us)
        st.sec_rc_gap_max_us = std::max(st.sec_rc_gap_max_us, now - st.last_rc_us);
      st.rc_gap_ms = st.sec_rc_gap_max_us / 1000;
      st.sec_rc_gap_max_us = 0;
      const uint64_t ok = st.rx_delivered[0] + l.receiver().rc_delivered(), bad = l.receiver().drops(Drop::BadTag);
      if (ok > ctl_ok_prev) ctl_ok_sec = sec_n;
      ctl_status = control_status(psk.has_value(), s.link_up, l.peer_nonce() != 0, l.peer_key() == KeyMatch::Other, bad - ctl_bad_prev,
                                  ok - ctl_ok_prev, ctl_ok_sec ? sec_n - ctl_ok_sec : UINT64_MAX);
      ctl_ok_prev = ok;
      ctl_bad_prev = bad;
    }
    const TunRc u = tun_rc();
    std::snprintf(line, sizeof line,
        "{\"ev\":\"sec\",\"t\":%u,\"link_up\":%s,\"mcs\":%u,\"queue_ms\":%u,\"capacity_kbps\":%u,\"mode_kbps\":%u,\"rung\":%u,"
        "\"in\":{\"video\":%" PRIu64 ",\"control\":%" PRIu64 ",\"bad\":%" PRIu64 ",\"stale\":%" PRIu64 ",\"expired_video\":%" PRIu64
        ",\"expired_control\":%" PRIu64 ",\"overflow_video\":%" PRIu64 ",\"overflow_control\":%" PRIu64 ",\"held_ms\":%" PRIu64 ",\"drains\":%" PRIu64 "},"
        "\"tx\":{\"video\":%" PRIu64 ",\"control\":%" PRIu64 ",\"blind\":%" PRIu64 ",\"send_fail\":%" PRIu64
        ",\"delivered\":%" PRIu64 ",\"lost\":%" PRIu64 ",\"retried\":%" PRIu64 ",\"wait_max_ms\":%" PRIu64 ",\"send_max_us\":%" PRIu64
        ",\"usb_frames\":%" PRIu64 ",\"usb_urbs\":%" PRIu64 "},"
        "\"rx\":{\"video\":%" PRIu64 ",\"control\":%" PRIu64 ",\"dup\":%" PRIu64 ",\"heard\":%" PRIu64
        ",\"rssi\":%.1f,\"fcs_host\":%" PRIu64 ",\"unverified\":%" PRIu64 ",\"stbc\":%" PRIu64 ",\"ldpc\":%" PRIu64
        ",\"stale\":%" PRIu64 ",\"queue_full\":%" PRIu64 "},"
        "\"rcpt\":{\"send_fail\":%" PRIu64 ",\"heard\":%" PRIu64 ",\"lost\":%" PRIu64 ",\"late\":%" PRIu64
        ",\"rejected\":%" PRIu64 ",\"gap_max_ms\":%.1f,\"tx_gap_max_ms\":%.1f},"
        "\"out\":{\"video\":%" PRIu64 ",\"control\":%" PRIu64 ",\"absent\":%" PRIu64 ",\"full\":%" PRIu64
        ",\"errors\":%" PRIu64 ",\"statements\":%" PRIu64 ",\"statements_missed\":%" PRIu64 "},"
        "\"fec\":{\"recovered\":%" PRIu64 ",\"failed_blocks\":%" PRIu64 ",\"parity\":%" PRIu64 ",\"late_dropped\":%" PRIu64
        ",\"reordered\":%" PRIu64 ",\"late_passed\":%" PRIu64 "},"
        "\"ctl\":{\"status\":\"%s\",\"peer_nonce\":%s,\"no_key\":%" PRIu64 ",\"bad_tag\":%" PRIu64
        ",\"new_epoch\":%" PRIu64 "},"
        "\"tun\":{\"on\":%s,\"tx_pkts\":%" PRIu64 ",\"tx_bytes\":%" PRIu64 ",\"rx_pkts\":%" PRIu64 ",\"rx_bytes\":%" PRIu64
        ",\"drop_cap\":%" PRIu64 ",\"drop_14550\":%" PRIu64 ",\"drop_multicast\":%" PRIu64 ",\"write_fail\":%" PRIu64 "},"
        "\"rc\":{\"queued\":%" PRIu64 ",\"replaced\":%" PRIu64 ",\"expired\":%" PRIu64 ",\"sent\":%" PRIu64
        ",\"delivered\":%" PRIu64 ",\"lost\":%" PRIu64 ",\"gap_max_ms\":%" PRIu64 "},",
        sec_n, s.link_up ? "true" : "false", l.video_mcs(), s.queue_ms, s.capacity_kbps,
        o.role == 0 ? l.cap_kbps() : l.peer_cap_kbps(now / 1000),  // D39: the camera's mode; 0 = a ground not told yet
        unsigned(l.cam_rung(now / 1000)),  // D46: auto's rung, 1-5; 0 = not in auto or not known
        qs.queued[1], qs.queued[0], st.in_bad, st.in_stale, qs.expired[1], qs.expired[0], qs.overflow[1], qs.overflow[0], st.in_held_us / 1000, st.in_drains.load(std::memory_order_relaxed),
        st.sent[1], st.sent[0], st.blind, st.send_fail, st.judged_delivered, st.judged_lost, st.judged_retried, st.sec_video_wait_max_ms, st.sec_video_send_max_us,
        ad->usb_frames(), ad->tx_stats().submitted,  // D41
        st.rx_delivered[1], st.rx_delivered[0], st.rx_dup, st.heard,
        st.rssi_n ? double(st.rssi_sum) / double(st.rssi_n) : 0.0, rc.rx_fcs_host, rc.rx_unverified, rc.rx_stbc, rc.rx_ldpc, rx_stale, rc.rx_dropped_q, st.rcpt_send_fail,
        st.rcpt_heard, st.rcpt_lost, st.rcpt_late, st.rcpt_rejected, double(st.sec_rcpt_gap_max_us) / 1000.0,
        double(st.sec_rcpt_tx_gap_max_us) / 1000.0,
        out[1].sent, out[0].sent,
        out[0].absent + out[1].absent, out[0].full + out[1].full, out[0].errors + out[1].errors, stmt_sent,
        stmt_missed, fec.recovered, fec.failed_blocks, fec.parity_pkts, fec.late_dropped,
        fec.reordered, fec.late_passed, ctl_status,
        l.peer_nonce() ? "true" : "false", l.receiver().drops(Drop::NoKey), l.receiver().drops(Drop::BadTag),
        l.receiver().drops(Drop::NewControlEpoch), tun_fd >= 0 ? "true" : "false", u.tx_pkts, u.tx_bytes, u.rx_pkts,
        u.rx_bytes, u.drop_cap, u.drop_tel, u.drop_mcast, u.write_fail, u.rc_queued, u.rc_replaced, u.rc_expired, u.rc_sent,
        u.rc_delivered, u.rc_lost, u.rc_gap_ms);
    const HealthSample hs = sample(s.link_up, rc);
    st.sec_rcpt_gap_max_us = st.sec_rcpt_tx_gap_max_us = st.sec_video_wait_max_ms = st.sec_video_send_max_us = 0;
    Health h = assess(hs_prev, hs);
    // Down by design, not an outage; also the second after, which books the
    // scan's counter gap when frames resume.
    h.reasons |= moved_this_sec | moved_last_sec;
    moved_last_sec = moved_this_sec;
    moved_this_sec = (scan.running() ? uint32_t(kHealthScan) : 0u) |
                     (jump.state() != SyncedJump::State::Idle ? uint32_t(kHealthJump) : 0u);
    hs_prev = hs;
    const now_report rp = report_of(h, uint8_t(o.channel));
    now_report_encode(&rp, report);
    const std::string reasons = reasons_json(h.reasons);
    verdict = std::string("\"v\":\"") + verdict_name(h.verdict) + "\",\"r\":" + reasons;
    const size_t used = std::strlen(line);
    std::snprintf(line + used, sizeof line - used,
        "\"txr\":{\"n\":%" PRIu64 ",\"airings\":%" PRIu64 ",\"retry_drops\":%" PRIu64 ",\"expired\":%" PRIu64 "},"
        "\"health\":{\"verdict\":\"%s\",\"reasons\":%s,\"tx_delivered\":%" PRIu64 ",\"tx_lost\":%" PRIu64
        ",\"airings_per_frame\":%.3f,\"chip_drops\":%" PRIu64 ",\"host_drops\":%" PRIu64 ",\"rx_video\":%" PRIu64
        ",\"rx_lost\":%" PRIu64 ",\"rssi_dbm\":%.1f},\"busy\":{\"pct\":%d,\"own_tx\":%s},"
        "\"mute\":%s,\"ear\":{\"on\":%s,\"only\":%" PRIu64 ",\"late\":%" PRIu64 "}}",
        rc.txr_n, rc.txr_airings, rc.txr_retry_drops, rc.txr_expired, verdict_name(h.verdict),
        reasons.c_str(), h.tx_delivered, h.tx_lost, h.airings_per_frame, h.chip_drops, h.host_drops,
        h.rx_video, h.rx_lost, h.rssi_dbm, bp, bt ? "true" : "false", o.mute ? "true" : "false", ear ? "true" : "false",
        l.receiver().ear_only(), l.receiver().late());
    }
    report_out.send(report, sizeof report);  // after the lock, like the statement
    http.publish(line);
    lines.print("%s\n", line);  // one call: with -v, devourer's event lines come from other threads
  }

  ear_stop = true;
  {
    ShutdownWatchdog wd(logger, 3000);
    st.wake();
    sender.join();
    if (reader.joinable()) reader.join();
    // The link's own first: an MT7922 whose program ends without its stop can hang until the power is off, and an ear
    // that is slow to stop would use up the time.
    ad->stop();
    if (ear) ear->stop();
  }
  if (ear_work.valid()) {  // the link is over; one still being opened or closed gets its own time
    ShutdownWatchdog wd(logger, 5000, exit_code);
    ear_work.get();
  }
  return exit_code;
}
