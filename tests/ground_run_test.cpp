// SPDX-License-Identifier: GPL-2.0-only
// now_link's own loop, as a ground and (D51) as a camera, on a radio that is not one: this file's
// Adapter replaces src/radio.cpp's (see CMakeLists.txt). It plays a camera
// that another ground is linked to and counts what now_link hands it. A
// view-only ground (--mute) must hand it nothing and say what it hears.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "now/link.h"
#include "now/now_link.h"
#include "now/radio.h"

using namespace now;

static std::atomic<int> g_sent{0};         // frames handed to the radio
static std::atomic<int> g_ldpc{0}, g_long{0}, g_short_ldpc{0};  // of those LDPC, long enough for it, and LDPC though short
static std::atomic<bool> g_sends_ldpc{true};
static std::atomic<int> g_video_len{5};     // run()'s
static std::atomic<int> g_says{0}, g_said{0};  // heard_dbm: the played ground's, and now_link's as the played camera got it
static std::atomic<bool> g_retry{false};        // the camera's frames come with the Retry bit
static std::atomic<int> g_drop{0};               // every so many of the camera's frames is lost; 0: none
static std::atomic<bool> g_receipts{true};  // the camera's receipts
static std::atomic<bool> g_alone{false};    // no other ground: the camera hears now_link instead
static std::atomic<uint8_t> g_cam_key{0};   // xored into the camera's key: not 0, another key
static std::atomic<bool> g_camera{false};     // now_link is the camera
static std::atomic<bool> g_settings{false};  // the camera says a SETTINGS every 100 ms
static std::atomic<int> g_power{0}, g_power_sets{0}, g_power_skip{0}, g_power_refuse{0};  // after skip writes, refuse: the next so many, as a chip does: 0
static std::atomic<int> g_tunes{0};
static std::atomic<bool> g_jump{false};  // the ground announces a jump now
static std::atomic<int> g_mode_cmd{-1};  // the ground announces this mode now, and goes to its width with now_link
static std::atomic<bool> g_narrow{false}, g_has_narrow{true};       // now_link's adapter: at 10 MHz, and whether it can
static std::atomic<bool> g_peer_narrow{false}, g_peer_deaf{false};  // the other end's width, and one that takes no command
static std::atomic<bool> g_power_block{false};  // a power write waits
static std::atomic<bool> g_two{false};  // a ground with an ear: one camera, heard by both adapters
static std::atomic<bool> g_hears_ldpc{true};  // of the adapter opened last
static std::atomic<int> g_old_ms{-1};  // the first frames are 1.4 s old, and come so long after the start
static std::atomic<uint64_t> g_first_us{0};  // when the first of them came
static int g_two_up = 0;  // adapters brought up while g_two: the second is the ear
static std::mutex g_text_mu;
static std::vector<std::vector<uint8_t>> g_texts;  // SETs a camera heard, or SETTINGS a ground heard
static std::vector<uint8_t> g_ask;  // a SET for the ground to send now, repeated as a ground repeats it
static RadioCfg g_cfg;                     // what now_link opened it with
static Psk test_psk() {
  Psk k{};
  for (size_t i = 0; i < k.size(); i++) k[i] = uint8_t(i);
  return k;
}

namespace now {
struct Adapter::Impl {
  std::mutex mu;
  std::condition_variable cv;
  std::deque<RxFrame> q;
  std::deque<std::vector<uint8_t>> sent;  // now_link's, for the camera to hear
  int ev = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  std::atomic<bool> stop{false};
  std::thread cam;
  void put(std::vector<uint8_t> f) {
    if (g_narrow != g_peer_narrow) return;  // on two widths nobody hears the other
    if (!g_first_us) g_first_us = now_us();
    {
      std::lock_guard<std::mutex> lk(mu);
      RxFrame r;
      r.t_us = now_us(), r.rssi_dbm = -50, r.mpdu = std::move(f);
      q.push_back(std::move(r));
    }
    const uint64_t one = 1;
    (void)!write(ev, &one, sizeof one);
    cv.notify_all();
  }
  static void note(const Verdict& v) {
    if (v.kind == Verdict::Kind::Receipt && v.receipt.heard_dbm) g_said = v.receipt.heard_dbm;
    if (v.kind != Verdict::Kind::Command || !v.payload_len || (v.payload[0] != kCmdSet && v.payload[0] != kCmdSettings)) return;
    std::lock_guard<std::mutex> lk(g_text_mu);
    g_texts.emplace_back(v.payload, v.payload + v.payload_len);
  }
  // The other way about: a ground with its camera, now_link.
  void run_ground() {
    LinkConfig c;
    c.link_id = g_cfg.link_id, c.psk = test_psk(), c.role = 1, c.epoch = 33, c.ctl_nonce = 7;
    Link ground(c);
    Handover h;
    int move_to = 0;
    uint64_t move_ms = 0;
    for (int n = 0; !stop; n++, usleep(2000)) {
      const uint64_t ms = now_us() / 1000;
      std::deque<std::vector<uint8_t>> heard;
      {
        std::lock_guard<std::mutex> lk(mu);
        heard.swap(sent);
      }
      static int nth = 0;
      if (g_retry)
        for (auto& g : heard) g[1] |= 0x08;
      for (const auto& g : heard)
        if (const int d = g_drop; !d || ++nth % d) note(ground.on_frame(g.data(), g.size(), ms).v);
      if (n % 13 == 0 && g_receipts) put(ground.receipt_frame(int8_t(g_says)));
      {
        std::lock_guard<std::mutex> lk(g_text_mu);
        if (!g_ask.empty()) ground.announce_text(g_ask, ms + 500), g_ask.clear();
      }
      if (g_jump.exchange(false)) ground.announce_jump(44, ms + 500);
      if (const int m = g_mode_cmd.exchange(-1); m >= 0) ground.announce_mode(uint8_t(m), ms + 500), move_to = m, move_ms = ms + 500;
      if (move_ms && ms >= move_ms) {
        move_ms = 0;
        if (!g_peer_deaf) g_peer_narrow = mode_narrow(uint8_t(move_to)), ground.expect_mode(uint8_t(move_to));  // deaf: it stays where it is
      }
      while (ground.next(ms, &h) == Link::Next::Frame) put(h.mpdu);
    }
  }
  // One camera for two adapters (g_two), this one and the ear: RTP video, no
  // parity. Of 10 datagrams this one misses one and the ear brings it, but only
  // after the next; one of 97 reaches neither.
  static inline std::mutex two_mu;
  static inline Impl* ear = nullptr;
  void run_two() {
    LinkConfig c;
    c.link_id = g_cfg.link_id, c.psk = test_psk(), c.epoch = 11, c.ctl_nonce = 5;
    Link camera(c);
    Handover h;
    std::vector<uint8_t> late;
    if (const int wait = g_old_ms; wait >= 0) {  // the ear's first, as run()'s
      for (bool up = false; !up && !stop; usleep(100)) {
        std::lock_guard<std::mutex> lk(two_mu);
        up = ear;
      }
      usleep(useconds_t(wait) * 1000);
      for (int n = 0; n < 708 && !stop; n++) {
        const uint64_t ms = now_us() / 1000;
        std::vector<uint8_t> rtp(200, 9);
        rtp[0] = 0x80, rtp[1] = 97, rtp[2] = uint8_t((64200 + n) >> 8), rtp[3] = uint8_t(64200 + n);
        camera.push(Stream::Video, rtp, ms);
        while (camera.next(ms, &h) == Link::Next::Frame)
          if (std::lock_guard<std::mutex> lk(two_mu); n < 8 && ear) ear->put(h.mpdu);
      }
    }
    for (uint16_t seq = 65000; !stop; seq++, usleep(2000)) {
      const uint64_t ms = now_us() / 1000;
      std::vector<uint8_t> rtp(200, 1);
      rtp[0] = 0x80, rtp[1] = 97, rtp[2] = uint8_t(seq >> 8), rtp[3] = uint8_t(seq);
      camera.push(Stream::Video, rtp, ms);
      while (camera.next(ms, &h) == Link::Next::Frame) {
        if (seq % 97 == 0) continue;
        if (seq % 10 == 5 && late.empty()) {
          late = h.mpdu;
          continue;
        }
        std::lock_guard<std::mutex> lk(two_mu);
        if (!ear) continue;
        {
          std::scoped_lock both(mu, ear->mu);  // seen together: the order is the stamps'
          const auto add = [](Impl* a, std::vector<uint8_t> f, uint64_t t) {
            RxFrame x;
            x.t_us = t, x.rssi_dbm = -50, x.mpdu = std::move(f);
            a->q.push_back(std::move(x));
          };
          const uint64_t t = now_us();
          add(this, h.mpdu, t);
          if (!late.empty()) add(ear, std::move(late), t + 1), late.clear();
          add(ear, h.mpdu, t + 2);
        }
        const uint64_t one = 1;
        (void)!write(ev, &one, sizeof one);
        (void)!write(ear->ev, &one, sizeof one);
      }
    }
  }
  // Video every 2 ms, control for the other ground every 20, a receipt every 26.
  void run() {
    if (g_camera) return run_ground();
    if (g_two) return run_two();
    LinkConfig c;
    Psk key = test_psk();
    key[0] ^= g_cam_key;
    c.link_id = g_cfg.link_id, c.psk = key, c.epoch = 11, c.ctl_nonce = 5;
    Link camera(c);
    c.role = 1, c.epoch = 22, c.ctl_nonce = 6;
    Link other(c);
    Handover h;
    int move_to = 0;
    uint64_t move_ms = 0;
    if (const int wait = g_old_ms; wait >= 0) {  // as an RTL8812EU: 8 from its bring-up, then deaf for 700
      usleep(useconds_t(wait) * 1000);
      for (int n = 0; n < 708 && !stop; n++) {
        const uint64_t ms = now_us() / 1000;
        camera.push(Stream::Video, std::vector<uint8_t>(200, 9), ms);
        while (camera.next(ms, &h) == Link::Next::Frame)
          if (n < 8) put(h.mpdu);
      }
    }
    for (int n = 0; !stop; n++) {
      const uint64_t ms = now_us() / 1000;
      if (move_ms && ms >= move_ms) move_ms = 0, g_peer_narrow = mode_narrow(uint8_t(move_to)), camera.set_mode(uint8_t(move_to));
      if (n % 13 == 0) {
        std::deque<std::vector<uint8_t>> heard;
        if (g_alone) {
          std::lock_guard<std::mutex> lk(mu);
          heard.swap(sent);
        } else {
          heard.push_back(other.receipt_frame());
        }
        for (const auto& g : heard) {
          const Verdict v = camera.on_frame(g.data(), g.size(), ms).v;
          note(v);
          if (v.kind != Verdict::Kind::Command || g_peer_deaf) continue;
          if (const auto m = decode_mode_cmd(v.payload, v.payload_len); m && m->mode != camera.mode() && !move_ms) move_to = m->mode, move_ms = ms + m->ms_left;
        }
        if (g_settings && n % 52 == 0) camera.announce_text({kCmdSettings, 'a', '=', '1', ' ', 'b', '=', '-', '2'}, ms + 10);
        const auto r = camera.receipt_frame();
        if (g_receipts) put(r);
      }
      if (n % 10 == 0) camera.push(Stream::Control, std::vector<uint8_t>(40, 1), ms);
      camera.push(Stream::Video, std::vector<uint8_t>(200, 1), ms);
      while (camera.next(ms, &h) == Link::Next::Frame) put(h.mpdu);
      usleep(2000);
    }
  }
};
Adapter::Adapter() : impl_(new Impl) {}
Adapter::~Adapter() {
  stop();
  ::close(impl_->ev);
}
std::unique_ptr<Adapter> Adapter::open(const AdapterSpec& spec, const RadioCfg& cfg, Logger_t, std::string*) {
  g_cfg = cfg;
  g_narrow = cfg.narrow && g_has_narrow;
  g_hears_ldpc = spec.pid != 0xf72b;  // as an RTL8733B
  g_power = g_power_refuse > 0 ? g_power_refuse--, 0 : cfg.txpwr_offset_qdb.value_or(0);
  return std::unique_ptr<Adapter>(new Adapter);
}
bool Adapter::bring_up(std::string*) {
  if (std::lock_guard<std::mutex> lk(Impl::two_mu); g_two && g_two_up++) return Impl::ear = impl_.get(), true;
  impl_->cam = std::thread([im = impl_.get()] { im->run(); });
  return true;
}
void Adapter::stop() {
  if (std::lock_guard<std::mutex> lk(Impl::two_mu); Impl::ear == impl_.get()) Impl::ear = nullptr;
  impl_->stop = true;
  if (impl_->cam.joinable()) impl_->cam.join();
}
bool Adapter::pop_rx(RxFrame* out, int timeout_ms) {
  std::unique_lock<std::mutex> lk(impl_->mu);
  if (!impl_->cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&] { return !impl_->q.empty(); })) return false;
  *out = std::move(impl_->q.front());
  impl_->q.pop_front();
  return true;
}
int Adapter::rx_fd() const { return impl_->ev; }
bool Adapter::send(const devourer::TxMode& m, const uint8_t* mpdu, size_t len) {
  g_ldpc += m.ldpc, g_long += len >= kLdpcMinMpdu, g_short_ldpc += m.ldpc && len < kLdpcMinMpdu;
  std::lock_guard<std::mutex> lk(impl_->mu);
  if (g_narrow == g_peer_narrow) impl_->sent.emplace_back(mpdu, mpdu + len);
  return g_sent++, true;
}
size_t Adapter::send_batch(const Tx* f, size_t n) {
  for (size_t i = 0; i < n; i++) send(f[i].mode, f[i].mpdu, f[i].len);
  return n;
}
void Adapter::set_tx_report_sink(std::function<void(const devourer::TxReport&)>) {}
void Adapter::set_scan(bool) {}
bool Adapter::retune(uint8_t, bool narrow, bool, std::string*) { return g_tunes++, g_narrow = narrow, true; }
bool Adapter::narrow() const { return g_narrow; }
bool Adapter::has_narrow() const { return g_has_narrow; }
void Adapter::occ_reset(uint64_t) {}
Adapter::Occ Adapter::occ() const { return {}; }
bool Adapter::rx_sees_all() const { return true; }
uint32_t Adapter::arm_busy(uint32_t) { return 0; }
bool Adapter::busy_armed() const { return false; }
bool Adapter::usb_agg() const { return false; }
bool Adapter::busy_elapsed(uint64_t) const { return false; }
std::optional<Adapter::Busy> Adapter::read_busy() { return std::nullopt; }
const char* Adapter::busy_src() const { return nullptr; }
const char* Adapter::chip_name() const { return "FAKE"; }
bool Adapter::stbc() const { return false; }
bool Adapter::ldpc_tx() const { return g_sends_ldpc; }
bool Adapter::ldpc_rx() const { return g_hears_ldpc; }
bool Adapter::be_access() const { return true; }
std::optional<int> Adapter::set_txpwr_qdb(int qdb) {
  g_power_sets++;
  while (g_power_block) std::this_thread::sleep_for(std::chrono::milliseconds(5));  // behind a stuck send
  if (g_power_skip > 0) g_power_skip--;
  else if (g_power_refuse > 0) return g_power_refuse--, qdb ? std::optional<int>(0) : std::nullopt;
  return g_power = qdb, qdb;
}
int Adapter::txpwr_qdb() const { return g_power; }
uint64_t Adapter::send_stuck_us() const { return 0; }
bool Adapter::watchdog() const { return false; }
devourer::TxStats Adapter::tx_stats() { return {}; }
uint64_t Adapter::usb_frames() const { return 0; }
Adapter::Counters Adapter::counters() const { return {}; }
bool Adapter::rx_failed(std::string*) const { return false; }
}  // namespace now

static sockaddr_un name(const std::string& n, socklen_t* len) {
  sockaddr_un a{};
  a.sun_family = AF_UNIX;
  std::memcpy(a.sun_path + 1, n.data(), n.size());
  *len = socklen_t(offsetof(sockaddr_un, sun_path) + 1 + n.size());
  return a;
}
static int bound(const std::string& n) {
  const int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  socklen_t len;
  const sockaddr_un a = name(n, &len);
  CHECK(bind(s, reinterpret_cast<const sockaddr*>(&a), len) == 0);
  return s;
}

// A POST's status and body.
static std::string post(uint16_t port, const std::string& target, bool marked = true, const char* host = "127.0.0.1:8093", const char* body = "") {
  const int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET, a.sin_port = htons(port), a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  std::string r;
  if (connect(s, reinterpret_cast<const sockaddr*>(&a), sizeof a) == 0) {
    const std::string q = (target == "/live" ? "GET " : "POST ") + target + " HTTP/1.1\r\nHost: " + host + "\r\n" + (marked ? "x-waybeam: 1\r\n" : "") + "\r\n" + body;
    (void)!write(s, q.data(), q.size());
    char b[2048];
    for (ssize_t n; (n = read(s, b, sizeof b)) > 0;) r.append(b, size_t(n));
  }
  close(s);
  const size_t at = r.find("\r\n\r\n");
  return r.substr(r.find(' ') + 1, 3) + (at == r.npos ? "" : " " + r.substr(at + 4));
}
static uint16_t free_port() {
  const int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  socklen_t l = sizeof a;
  (void)!bind(s, reinterpret_cast<const sockaddr*>(&a), l);
  getsockname(s, reinterpret_cast<sockaddr*>(&a), &l);
  close(s);
  return ntohs(a.sin_port);
}
static void ms_sleep(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static std::vector<std::vector<uint8_t>> texts() {
  std::lock_guard<std::mutex> lk(g_text_mu);
  return g_texts;
}
static std::string said(size_t k) {  // a SETTINGS' text
  const auto t = texts();
  return k < t.size() ? std::string(t[k].begin() + 1, t[k].end()) : "";
}
static bool wait_for(int ms, const std::function<bool()>& f) {
  for (; ms > 0; ms -= 10, ms_sleep(10))
    if (f()) return true;
  return false;
}

struct Result {
  int rc = -1, sent = 0, live = 0, up = 0, stmts = 0, stmt_up = 0, sets = 0;  // sets: /live with a camera's settings
  std::string last;  // the last /live
  bool has(const char* s) const { return last.find(s) != std::string::npos; }
};

// now_link as a ground for `ms`, with control and video pushed in all the while; the
// camera's receipts stop after `receipts_ms`.
static Result run(const std::string& dir, std::vector<std::string> extra, int ms, int receipts_ms = 1 << 30) {
  const std::string tag = "now-ground-run-" + std::to_string(getpid());
  const int live = bound(tag + "-live"), stmt = bound(tag + "-stmt");
  std::vector<std::string> a = {"now_link", "--role", "1", "--state", dir, "--psk", dir + "/psk", "--http-port", "0",
                                "--live-out", "@" + tag + "-live", "--statement-out", "@" + tag + "-stmt",
                                "--control-in", "@" + tag + "-ctl", "--video-in", "@" + tag + "-vid"};
  a.insert(a.end(), extra.begin(), extra.end());
  std::vector<char*> argv;
  for (std::string& s : a) argv.push_back(s.data());
  Result r;
  g_sent = 0, g_receipts = true, g_ldpc = 0, g_long = 0, g_short_ldpc = 0;
  const std::vector<uint8_t> video(size_t(g_video_len), 'v');
  std::atomic<bool> stop{false};
  std::thread app([&] {
    socklen_t len;
    const sockaddr_un ctl = name(tag + "-ctl", &len), vid = name(tag + "-vid", &len);  // names of one length
    char b[4096];
    for (int t = 0; t < ms; t += 5) {
      ssize_t n;
      while ((n = recv(live, b, sizeof b, MSG_DONTWAIT)) > 0) {
        r.last.assign(b, size_t(n));
        r.live++, r.sets += r.has("\"set\""), r.up += r.has("\"up\":true");
      }
      while ((n = recv(stmt, b, sizeof b, MSG_DONTWAIT)) > 0) {
        now_statement s;
        if (now_statement_decode(reinterpret_cast<uint8_t*>(b), size_t(n), &s)) r.stmts++, r.stmt_up += s.link_up;
      }
      (void)!sendto(live, "hello", 5, MSG_DONTWAIT, reinterpret_cast<const sockaddr*>(&ctl), len);
      (void)!sendto(live, video.data(), video.size(), MSG_DONTWAIT, reinterpret_cast<const sockaddr*>(&vid), len);
      if (t >= receipts_ms) g_receipts = false;
      usleep(5000);
    }
    stop = true;
  });
  r.rc = now_link_run(int(argv.size()), argv.data(), stop);
  stop = true;
  app.join();
  r.sent = g_sent;
  close(live), close(stmt);
  return r;
}

// D53: a camera's video goes LDPC where the chip can send it, from kLdpcMinMpdu up; not when told otherwise.
// Part of camera_run, which holds the camera's names.
static void coding_run(const char* dir) {
  g_camera = true;
  const auto camera = [&](std::vector<std::string> more, int len) {
    more.insert(more.begin(), {"--role", "0", "--adapter", "0bda:f72b", "--link-id", "5743"});
    g_video_len = len;
    const int rc = run(dir, more, 400).rc;
    g_video_len = 5;
    return rc;
  };
  CHECK(camera({}, 1000) == 0 && g_long > 20 && g_ldpc == g_long && g_short_ldpc == 0);
  CHECK(camera({}, 200) == 0 && g_sent > 20 && g_ldpc == 0);
  CHECK(camera({"--no-ldpc"}, 1000) == 0 && g_long > 20 && g_ldpc == 0);
  g_sends_ldpc = false;  // a chip that cannot: BCC, unless asked for
  CHECK(camera({}, 1000) == 0 && g_long > 20 && g_ldpc == 0);
  CHECK(camera({"--ldpc"}, 1000) == 2);
  g_sends_ldpc = true, g_camera = false;
}

// D51, a camera: a SET once to its helper, the helper's text out, and a power that goes back.
static void camera_run(const char* dir, const std::string& psk) {
  // The name is the camera's own, one per machine: runs of other build trees have their turn first.
  const int helper = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  socklen_t own_len;
  const sockaddr_un own = name("now-set", &own_len);
  const bool ours = wait_for(600000, [&] { return bind(helper, reinterpret_cast<const sockaddr*>(&own), own_len) == 0; });
  CHECK(ours);
  if (!ours) {
    close(helper);
    return;
  }
  const std::string stmt_name = "now-camera-run-" + std::to_string(getpid());
  const int stmt = bound(stmt_name);
  const uint16_t port = free_port();
  std::atomic<bool> stop{false};
  std::vector<std::string> a = {"now_link", "--role", "0", "--state", dir, "--psk", psk, "--adapter", "0bda:f72b", "--link-id", "5743",
                                "--txpwr-qdb", "-12", "--http-port", std::to_string(port), "--statement-out", "@" + stmt_name};
  std::vector<char*> argv;
  for (std::string& s : a) argv.push_back(s.data());
  g_receipts = true, g_camera = true;
  int rc = -1;
  std::thread cam([&] { rc = now_link_run(int(argv.size()), argv.data(), stop); });
  socklen_t len;
  const sockaddr_un to = name("now-settings", &len);
  const auto say = [&](const char* t) { return sendto(helper, t, strlen(t), 0, reinterpret_cast<const sockaddr*>(&to), len) > 0; };
  CHECK(wait_for(2000, [&] { return say("rec=0"); }));
  CHECK(wait_for(2000, [&] { return !texts().empty(); }));
  ms_sleep(400);
  const size_t first = texts().size();  // up to 3: the first tagged frame may only move the ground's nonce (WIRE §7.6)
  CHECK(first <= 3 && said(0) == "rec=0");
  say("rec=0 rec=1"), say("Bad"), say("rec=1");  // two that are not a text, and a change
  ms_sleep(400);
  CHECK(texts().size() == first + 3 && said(first + 2) == "rec=1");
  CHECK(wait_for(2500, [&] { return texts().size() == first + 6; }));  // again after 2 s
  const auto ask = [&](std::vector<uint8_t> p) {
    std::lock_guard<std::mutex> lk(g_text_mu);
    g_ask = std::move(p);
  };
  const auto helped = [&] {
    ms_sleep(650);
    std::vector<std::string> v;
    char b[100];
    for (ssize_t n; (n = recv(helper, b, sizeof b, MSG_DONTWAIT)) > 0;) v.emplace_back(b, size_t(n));
    return v;
  };
  ask({kCmdSet, 9, 'r', '=', '1'});
  CHECK(helped() == std::vector<std::string>{"\x09r=1"});  // ten copies, one request
  ask({kCmdSet, 10, 'r', '=', '1'});
  CHECK(helped() == std::vector<std::string>{"\nr=1"});
  ask({kCmdSet, 11, 'r', '=', '1', '&', 'k', '=', '2'});
  CHECK(helped().empty());
  // Lower: back when the link goes. The link is up and stays up on receipts alone, whatever
  // becomes of the video: the deadline is what ends such a trial.
  CHECK(post(port, "/txpwr?qdb=-40&trial_s=1") == "200 -40\n" && g_power == -40);
  CHECK(post(port, "/txpwr?qdb=-40&trial_s=61").substr(0, 3) == "400" && post(port, "/txpwr?qdb=-40&trial_s=x").substr(0, 3) == "400");
  CHECK(wait_for(1500, [&] { return g_power == -12; }));
  CHECK(post(port, "/txpwr?qdb=-40&trial_s=30") == "200 -40\n");
  ms_sleep(200);
  CHECK(g_power == -40);
  g_receipts = false;
  CHECK(wait_for(1800, [&] { return g_power == -12; }));  // the 1 s rule, well before the 30 s
  CHECK(post(port, "/txpwr?qdb=0&trial_s=2") == "200 0\n");  // higher, with the link down: it gets its time
  ms_sleep(1000);
  CHECK(g_power == 0);
  CHECK(wait_for(1800, [&] { return g_power == -12; }));
  CHECK(post(port, "/txpwr?qdb=-4&trial_s=1") == "200 -4\n" && post(port, "/txpwr?qdb=-5&keep=1").substr(0, 3) == "409" &&
        post(port, "/txpwr?qdb=-4&keep=1") == "200 -4\n");  // kept
  const int sets = g_power_sets;
  ms_sleep(1300);
  CHECK(g_power == -4 && g_power_sets == sets);
  // Too late to keep one: it stays gone. The chip refusing the way back: tried until it takes.
  CHECK(post(port, "/txpwr?qdb=-40&trial_s=20") == "200 -40\n");
  CHECK(wait_for(1000, [&] { return g_power == -4; }));  // the link is down
  CHECK(post(port, "/txpwr?qdb=-40&keep=1").substr(0, 3) == "409" && g_power == -4);
  CHECK(post(port, "/txpwr?qdb=0&trial_s=1") == "200 0\n");
  g_power_refuse = 2;
  CHECK(wait_for(3500, [&] { return g_power == -4; }) && g_power_refuse == 0);
  g_power_refuse = 1;
  CHECK(post(port, "/txpwr?qdb=-40&trial_s=5").substr(0, 3) == "503" && g_power == -4);  // no way back, no trial
  // Back to 0, the chip's own power, refused: that is no 0 taken.
  CHECK(post(port, "/txpwr?qdb=0") == "200 0\n");
  g_power_skip = 1, g_power_refuse = 2;  // the trial's own write, then the way back: at once, the link is down
  CHECK(post(port, "/txpwr?qdb=-40&trial_s=2") == "200 -40\n");
  CHECK(wait_for(3500, [&] { return g_power == 0; }) && g_power_refuse == 0);
  CHECK(post(port, "/txpwr?qdb=-4") == "200 -4\n");
  // The way back stuck behind a send: the main loop runs on, so its watchdog can see it.
  CHECK(post(port, "/txpwr?qdb=0&trial_s=1") == "200 0\n");
  g_power_block = true;
  ms_sleep(1300);
  const auto stmts = [&] {
    char b[64];
    int n = 0;
    while (recv(stmt, b, sizeof b, MSG_DONTWAIT) > 0) n++;
    return n;
  };
  stmts();
  ms_sleep(1000);
  CHECK(stmts() >= 7 && g_power == 0);
  g_power_block = false;
  CHECK(wait_for(1000, [&] { return g_power == -4; }));
  // D52: a limit. A power over it is refused, one set is held to it and is back without it; a lost link changes nothing.
  CHECK(post(port, "/txpwr?qdb=-40") == "200 -40\n" && post(port, "/txpwr?max=1").substr(0, 3) == "400");
  CHECK(post(port, "/txpwr?max=-50") == "200 -50\n" && wait_for(1000, [&] { return g_power == -50; }));
  CHECK(wait_for(1000, [&] { return post(port, "/live").find("\"txm\":-50") != std::string::npos; }));
  CHECK(post(port, "/txpwr?qdb=-49").substr(0, 3) == "403" && post(port, "/txpwr?qdb=-49&trial_s=5").substr(0, 3) == "403");
  CHECK(post(port, "/txpwr?max=none") == "200 none\n" && wait_for(1000, [&] { return g_power == -40; }));
  CHECK(post(port, "/txpwr?qdb=auto") == "200 auto\n" && wait_for(1000, [&] { return g_power == 0; }));  // no limit, no link: the most
  CHECK(post(port, "/txpwr?qdb=-4") == "200 -4\n");
  // A jump that takes the link down does not end a lower power's trial.
  g_receipts = true;
  const size_t before = texts().size();
  CHECK(wait_for(3000, [&] { return say("rec=0"), ms_sleep(90), texts().size() > before; }));  // up again
  CHECK(post(port, "/txpwr?qdb=-40&trial_s=20") == "200 -40\n");
  g_jump = true;
  ms_sleep(700);
  g_receipts = false;
  ms_sleep(2500);
  CHECK(g_power == -40);
  stop = true;
  cam.join();
  CHECK(rc == 0);

  {  // The 10 MHz mode, a camera: with its ground it changes at the command's deadline and keeps the mode once the
     // link has held there; with none it goes back and keeps the old one; its own page changes it only while no ground is linked.
    const std::string cap = std::string(dir) + "/cap";
    const auto saved = [&] { std::string s; std::getline(std::ifstream(cap), s); return s; };
    std::ofstream(cap) << "auto\n";
    const uint16_t p = free_port();
    std::vector<std::string> b = {"now_link", "--role", "0", "--state", dir, "--psk", psk, "--adapter", "0bda:f72b", "--link-id", "5743", "--txpwr-qdb", "-12",
                                  "--http-port", std::to_string(p), "--statement-out", "@" + stmt_name};
    std::vector<char*> bv;
    for (std::string& s : b) bv.push_back(s.data());
    stop = false, g_receipts = true;
    std::thread again([&] { rc = now_link_run(int(bv.size()), bv.data(), stop); });
    const auto live = [&](const char* s) { return post(p, "/live").find(s) != std::string::npos; };
    CHECK(wait_for(3000, [&] { return live("\"up\":true"); }));
    CHECK(!g_cfg.narrow && !g_cfg.track_crystal && live("\"width\":20,\"widths\":[20,10]"));
    CHECK(post(p, "/mode?kbps=1500").substr(0, 3) == "409" && !g_narrow);  // the ground would stay behind
    g_mode_cmd = NOW_MODE_10MHZ;
    ms_sleep(300);
    CHECK(!g_narrow && live("\"jp\":\"armed\""));
    CHECK(wait_for(1000, [] { return bool(g_narrow); }) && saved() == "auto");
    CHECK(wait_for(1000, [&] { return live("\"cap\":1500"); }) && live("\"width\":10") && post(p, "/mode?kbps=1500").substr(0, 3) != "200");
    stmts();
    now_statement s{};
    uint8_t sb[200];
    CHECK(wait_for(500, [&] { const ssize_t n = recv(stmt, sb, sizeof sb, MSG_DONTWAIT); return n > 0 && now_statement_decode(sb, size_t(n), &s); }));
    CHECK(s.capacity_kbps == 1500 && s.mode == NOW_MODE_10MHZ);
    CHECK(wait_for(4000, [&] { return saved() == "1500"; }) && g_narrow && live("\"up\":true"));
    g_peer_deaf = true;  // the way to 20: the ground stays where it is, and is there when the camera comes back
    g_mode_cmd = NOW_MODE_AUTO;
    CHECK(wait_for(1500, [] { return !g_narrow; }) && saved() == "1500" && g_peer_narrow);
    CHECK(wait_for(12000, [] { return bool(g_narrow); }) && saved() == "1500");
    CHECK(wait_for(3000, [&] { return live("\"up\":true"); }) && live("\"cap\":1500"));
    g_receipts = false;
    CHECK(wait_for(3000, [&] { return live("\"up\":false"); }));
    ms_sleep(500);
    CHECK(post(p, "/mode?kbps=8000").substr(0, 3) == "409" && g_narrow);  // a fade: its ground may still be there
    CHECK(wait_for(9000, [&] { return post(p, "/mode?kbps=8000").substr(0, 3) == "202"; }));  // nobody is linked
    CHECK(wait_for(1000, [&] { return !g_narrow && saved() == "8000" && live("\"width\":20"); }));
    stop = true;
    again.join();
    CHECK(rc == 0);
    g_peer_narrow = g_peer_deaf = false;
    g_has_narrow = false;  // a saved 1500 on a chip without the width: 20 MHz and the default mode, the file as it was
    std::ofstream(cap) << "1500\n";
    stop = false;
    std::thread third([&] { rc = now_link_run(int(bv.size()), bv.data(), stop); });
    CHECK(wait_for(3000, [&] { return live("\"width\":20,\"widths\":[20]") && live("\"auto\":true"); }) && saved() == "1500");
    stop = true;
    third.join();
    CHECK(rc == 0);
    g_has_narrow = true;
    unlink(cap.c_str());
  }

  // D52: auto by the ground's word alone, the health page's port taken: at the limit from the
  // start, down once it is heard well, and at the limit again when the receipts stop.
  const int taken = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  sockaddr_in sa{};
  sa.sin_family = AF_INET;
  socklen_t sl = sizeof sa;
  CHECK(!bind(taken, reinterpret_cast<const sockaddr*>(&sa), sl) && !listen(taken, 1) && !getsockname(taken, reinterpret_cast<sockaddr*>(&sa), &sl));
  int turn = 0;
  for (const uint16_t p : {ntohs(sa.sin_port), uint16_t(0), uint16_t(0)}) {
    turn++;
    std::vector<std::string> b = {"now_link", "--role", "0", "--state", dir, "--psk", psk, "--adapter", "0bda:f72b", "--link-id", "5743",
                                  "--txpwr-qdb", "auto", "--txpwr-max-qdb", "-10", "--http-port", std::to_string(p), "--video-in", "@" + stmt_name + "-v"};
    std::vector<char*> bv;
    for (std::string& s : b) bv.push_back(s.data());
    stop = false, g_power = 1, g_receipts = true, g_says = -30, g_drop = p ? 0 : 400;
    g_power_refuse = 2;  // at bring-up too
    std::thread again([&] { rc = now_link_run(int(bv.size()), bv.data(), stop); });
    CHECK(wait_for(2000, [&] { return g_power == -10; }));
    std::atomic<bool> fed{false};
    std::thread feed([&] {  // about 450 a second
      socklen_t vl;
      const sockaddr_un v = name(stmt_name + "-v", &vl);
      for (; !fed; usleep(2200)) (void)!sendto(helper, "hello", 5, MSG_DONTWAIT, reinterpret_cast<const sockaddr*>(&v), vl);
    });
    {
      CHECK(!wait_for(8000, [&] { return g_power != -10; }) && wait_for(6000, [&] { return g_power <= -18; }));
      if (turn == 1) g_receipts = false;  // silence
      if (turn == 2) g_drop = 20;  // 5 % lost
      if (turn == 3) g_retry = true;
      CHECK(wait_for(2500, [&] { return g_power == -10; }));
    }
    fed = true, feed.join(), g_drop = 0, g_retry = false;
    stop = true;
    again.join();
    CHECK(rc == 0);
  }
  coding_run(dir);
  close(taken), close(helper), close(stmt);
}

int main(int argc, char**) {
  char tmpl[] = "/tmp/ground_run_test.XXXXXX";
  const char* dir = mkdtemp(tmpl);
  CHECK(dir != nullptr);
  if (!dir) return check_done("ground_run");
  const std::string psk = std::string(dir) + "/psk";
  std::ofstream(psk) << "000102030405060708090a0b0c0d0e0f\n";
  chmod(psk.c_str(), 0600);

  if (argc > 1) camera_run(dir, psk);  // the two halves run side by side
  else {
  {  // view only, beside a linked ground, with the craft's key and control to send
    const Result r = run(dir, {"--adapter", "0bda:b812", "--mute", "--range-km", "10"}, 2400);
    CHECK(r.rc == 0 && r.live > 20 && r.stmts > 10);
    CHECK(r.sent == 0);
    CHECK(!g_cfg.ack_addr);
    CHECK(g_cfg.aifs_us == -1 && !g_cfg.access_asked);  // a range is nothing to a ground that sends nothing
    CHECK(r.up == 0 && r.stmt_up == 0);
    CHECK(r.has("\"mute\":true") && r.has("\"cj\":0") && r.has("\"view_only_why\":\"other_ground\""));
    CHECK(r.has("\"v\":\"good\",\"r\":[]") && r.has("\"lost\":0.00"));  // the other's control is not lost video
  }
  {  // the camera's receipts stop: said while they are missing, not once they are back
    const Result r = run(dir, {"--adapter", "0bda:b812", "--mute"}, 3300, 1000);
    CHECK(r.has("\"v\":\"degraded\"") && r.has("\"receipt_gap\"") && !r.has("view_only_why"));
  }
  {  // the same ground without --mute sends, and sees the other one while it does
    const Result r = run(dir, {"--adapter", "0bda:b812", "--range-km", "10"}, 1200);
    CHECK(r.rc == 0 && r.sent > 10 && g_cfg.ack_addr);
    CHECK(g_cfg.aifs_us == 113 && g_cfg.access_asked);
    CHECK(!r.has("\"mute\"") && r.has("\"view_only_why\":\"other_ground\""));
    CHECK(r.has("\"lost\":0.00"));  // control for the other ground is not lost video here either
  }
  {  // alone with its camera: the ground the camera holds is this one
    g_alone = true;
    Result r = run(dir, {"--adapter", "0bda:b812"}, 1500);
    CHECK(r.up > 0 && r.has("\"up\":true") && r.has("\"km\":\"ours\"") && r.has("\"view_only_why\":\"none\""));
    g_cam_key = 1;  // and one that holds another key
    r = run(dir, {"--adapter", "0bda:b812"}, 800);
    CHECK(r.has("\"up\":true") && r.has("\"view_only_why\":\"other_key\""));
    g_cam_key = 0, g_alone = false;
  }
  // Frames from the radio's bring-up, whenever they come: none for the player,
  // from the ear neither. First ones after a second are a camera's: all of them.
  for (const auto& [wait, two, ms] : {std::array{0, 0, 700}, {2, 0, 700}, {60, 0, 700}, {1300, 0, 2000}, {2, 1, 700}, {60, 1, 700}}) {
    g_old_ms = wait, g_two = two, g_two_up = 0;
    const std::string out = "now-ground-run-" + std::to_string(getpid()) + "-out";
    const int vid = bound(out);
    std::atomic<bool> done{false};
    int n = 0, old = 0;
    uint64_t first_us = 0;
    g_first_us = 0;
    const int k = two ? 100 : 0;  // the ear's camera sends RTP
    std::thread app([&] {
      uint8_t b[4096];
      while (!done) {
        if (recv(vid, b, sizeof b, MSG_DONTWAIT) < 1) {
          usleep(500);
          continue;
        }
        if (!n++) first_us = now_us();
        old += b[k] == 9;
      }
    });
    std::vector<std::string> a = {"--adapter", "0bda:b812", "--mute", "--video-out", "@" + out};
    if (two) a.insert(a.end(), {"--ear", "0bda:c812"});
    const Result r = run(dir, a, ms);
    done = true;
    app.join();
    close(vid);
    const int want = wait > 1000 ? 8 : 0;
    const int after_ms = int(int64_t(first_us - g_first_us) / 1000);  // the 30 ms, and a slow host's delay
    if (old != want || after_ms > 250) std::printf("old frames after %d ms, ear %d: %d of %d, the first out %d ms after the first in\n", wait, two, old, n, after_ms);
    CHECK(r.rc == 0 && n > 100 && old == want && after_ms <= 250);
    g_old_ms = -1, g_two = false;
  }
  {  // an ear (D35), no parity: what only it heard comes late and leaves in its place
    g_two = true, g_two_up = 0;
    const std::string out = "now-ground-run-" + std::to_string(getpid()) + "-out";
    const int vid = bound(out);
    std::atomic<bool> done{false};
    int n = 0, back = 0, filled = 0;
    std::thread app([&] {
      uint8_t b[4096];
      for (int last = -1; !done;) {
        if (recv(vid, b, sizeof b, MSG_DONTWAIT) < 4) {
          usleep(500);
          continue;
        }
        const uint16_t seq = uint16_t(b[2] << 8 | b[3]);
        // Not where the ground started between a late one and its next: it cannot know that one is missing.
        back += last >= 0 && int16_t(uint16_t(seq - last)) <= 0 && !(n == 1 && seq % 10 == 5 && uint16_t(last - seq) == 1);
        filled += seq % 10 == 5;
        last = seq, n++;
      }
    });
    const Result r = run(dir, {"--adapter", "0bda:b812", "--ear", "0bda:c812", "--mute", "--video-out", "@" + out}, 2000);
    done = true;
    app.join();
    close(vid);
    CHECK(r.rc == 0 && n > 300 && filled > 20 && back == 0);
    g_two = false;
  }
  // D10: an RTL8733B is for the camera only: no ground on it, and as an ear it is left out.
  CHECK(run(dir, {"--adapter", "0bda:f72b"}, 50).rc == 2);
  g_two = true, g_two_up = 0;
  CHECK(run(dir, {"--adapter", "0bda:b812", "--ear", "0bda:f72b", "--mute"}, 200).rc == 0 && g_two_up == 1);
  {  // nor one asked for over /ear; the next one asked for opens
    g_two_up = 0;
    const uint16_t port = free_port();
    int refused = -1;
    std::string first, second;
    std::thread ask([&] {
      ms_sleep(500);
      first = post(port, "/ear?adapter=0bda:f72b@1-1");
      ms_sleep(400);
      refused = g_two_up;
      second = post(port, "/ear?adapter=0bda:c812@1-2");
    });
    const Result r = run(dir, {"--adapter", "0bda:b812@2-1", "--mute", "--http-port", std::to_string(port)}, 1600);
    ask.join();
    CHECK(first.find("202") != std::string::npos && second.find("202") != std::string::npos);  // both were asked for
    CHECK(r.rc == 0 && refused == 1 && g_two_up == 2);
  }
  g_two = false;
  // The range as the radio gets it: the chip's longest, and --aifs over it.
  run(dir, {"--adapter", "0e8d:7612", "--range-km", "20"}, 50);
  CHECK(g_cfg.aifs_us == 151);
  run(dir, {"--adapter", "0bda:b812", "--range-km", "20", "--aifs", "60"}, 50);
  CHECK(g_cfg.aifs_us == 60);
  // An MT7921 / MT7922's is 18 us longer than asked, in 9 us steps, and stops at 151 (D47).
  static_assert(mt7921_aifs_us(-1) == 61 && mt7921_aifs_us(43) == 61 && mt7921_aifs_us(0) == 18);
  static_assert(mt7921_aifs_us(127) == 145 && mt7921_aifs_us(133) == 151 && mt7921_aifs_us(183) == 151);
  // Its firmware's directory reaches the radio, and nothing without the flag.
  run(dir, {"--adapter", "0bda:b812", "--fw-dir", "/fw"}, 50);
  CHECK(g_cfg.fw_dir == "/fw");
  run(dir, {"--adapter", "0bda:b812"}, 50);
  CHECK(g_cfg.fw_dir.empty() && g_cfg.track_crystal);
  // A built-in card's crystal is its Bluetooth's too: left alone, also where it is the ear or has a USB one.
  run(dir, {"--adapter", "pci:0000:02:00.0"}, 50);
  CHECK(!g_cfg.track_crystal);
  run(dir, {"--adapter", "0bda:b812", "--ear", "pci:0000:02:00.0"}, 50);
  CHECK(!g_cfg.track_crystal);
  run(dir, {"--adapter", "pci:0000:02:00.0", "--ear", "0bda:b812@1-2"}, 50);
  CHECK(g_cfg.track_crystal);

  {  // The 10 MHz mode, a ground alone with its camera: kept once both are there, back when the camera does not come,
     // and the state directory's width wins over --width.
    g_alone = true;
    const auto width = [&] { std::string s; std::getline(std::ifstream(std::string(dir) + "/width"), s); return s; };
    const uint16_t port = free_port();
    const auto live = [&](const char* s) { return post(port, "/live").find(s) != std::string::npos; };
    std::thread app([&] {
      CHECK(wait_for(2500, [&] { return post(port, "/mode?kbps=1500").substr(0, 3) == "202"; }));
      CHECK(wait_for(300, [&] { return live("\"width_change\":{\"n\":1,\"state\":\"asked\",\"cap\":1500}"); }) && live("\"width\":20"));
      CHECK(post(port, "/scan").substr(0, 3) == "409");
      CHECK(wait_for(5000, [&] { return live("\"state\":\"kept\""); }) && g_narrow && g_peer_narrow && width() == "10");
      CHECK(live("\"width\":10") && live("\"cap\":1500") && live("\"up\":true"));
      g_peer_deaf = true;
      CHECK(wait_for(1000, [&] { return post(port, "/mode?kbps=8000").substr(0, 3) == "202"; }));
      CHECK(wait_for(1500, [&] { return live("\"n\":2,\"state\":\"trial\""); }) && !g_narrow && width() == "10");
      CHECK(wait_for(12000, [&] { return live("\"n\":2,\"state\":\"reverted\""); }) && g_narrow && width() == "10");
      CHECK(wait_for(3000, [&] { return live("\"up\":true"); }));
    });
    const Result r = run(dir, {"--adapter", "0bda:b812", "--http-port", std::to_string(port)}, 21000);
    app.join();
    CHECK(r.rc == 0 && g_cfg.track_crystal && !g_cfg.narrow);
    run(dir, {"--adapter", "0bda:b812", "--width", "20", "--crystal", "51"}, 50);
    CHECK(g_cfg.narrow && g_cfg.crystal == 51);
    g_has_narrow = false, g_peer_narrow = false;
    unlink((std::string(dir) + "/width").c_str());
    const uint16_t p2 = free_port();
    std::string no;
    std::thread ask([&] { wait_for(2500, [&] { return (no = post(p2, "/mode?kbps=1500")).find("no 10 MHz") != std::string::npos; }); });
    const Result w = run(dir, {"--adapter", "0e8d:7612", "--width", "10", "--http-port", std::to_string(p2)}, 2600);
    ask.join();
    CHECK(w.rc == 0 && g_cfg.narrow && w.has("\"width\":20,\"widths\":[20]") && no.substr(0, 3) == "409");
    g_has_narrow = true, g_peer_deaf = false, g_alone = false;
  }
  {  // An ear for a link at 10 MHz: one known not to have it is refused at once, any other once open; one that has it runs.
    g_two = true, g_two_up = 0;
    const uint16_t port = free_port();
    std::string known, other, able;
    int refused = -1;
    std::thread ask([&] {
      CHECK(wait_for(2000, [&] { return post(port, "/live").find("\"width\":10") != std::string::npos; }));
      known = post(port, "/ear?adapter=0e8d:7612@7-1");
      g_has_narrow = false;
      other = post(port, "/ear?adapter=0bda:1234@1-1");
      ms_sleep(400);
      refused = g_two_up;
      g_has_narrow = true;
      able = post(port, "/ear?adapter=0bda:c812@1-2");
    });
    const Result r = run(dir, {"--adapter", "0bda:b812@2-1", "--mute", "--width", "10", "--http-port", std::to_string(port)}, 1800);
    ask.join();
    CHECK(known.substr(0, 3) == "409" && known.find("no 10 MHz") != std::string::npos);
    CHECK(other.substr(0, 3) == "202" && able.substr(0, 3) == "202" && refused == 1 && r.rc == 0 && g_two_up == 2);
    g_two = false;
    const uint16_t p2 = free_port();  // at 20 it is asked for as ever
    std::thread ask2([&] { wait_for(1500, [&] { return (known = post(p2, "/ear?adapter=0e8d:7612@7-1")).substr(0, 3) == "202"; }); });
    run(dir, {"--adapter", "0bda:b812@2-1", "--mute", "--http-port", std::to_string(p2)}, 900);
    ask2.join();
    CHECK(known.substr(0, 3) == "202");
  }

  {  // D51, a ground: /set goes out as a SET, and the camera's SETTINGS come in /live
    g_alone = true, g_settings = true;
    const uint16_t port = free_port();
    std::vector<std::string> got, web;
    std::thread app([&] {
      wait_for(1500, [&] { return post(port, "/set?rec=1", false).substr(0, 3) == "403"; });
      // What a web page can do: the header's text in a body; its own name for this host.
      web = {post(port, "/set?rec=1", false, "127.0.0.1", "\r\nX-Waybeam: 1\r\n"), post(port, "/set?rec=1", false, "127.0.0.1", "\r\nX-Waybeam: 1\r\n\r\n"),
             post(port, "/set?rec=1", true, "evil.example:8093"), post(port, "/set?rec=1", true, "127.0.0.1.evil.example"), post(port, "/set?rec=1", true, "")};
      wait_for(1500, [&] { return got = {post(port, "/set?rec=1")}, got[0].substr(0, 3) == "202"; });
      got.push_back(post(port, "/mode?kbps=8000"));  // the SET has its 500 ms to itself
      ms_sleep(700);
      for (const char* t : {"/set?rec", "/set?rec=1%20a=2", "/set?a=1&b=2", "/set?", "/set?a=0123456789012345678901234567890123456789012345678901234567890123"})
        got.push_back(post(port, t));
      got.push_back(post(port, "/txpwr?qdb=-4&trial_s=5"));  // a trial is a camera's
    });
    const Result r = run(dir, {"--adapter", "0bda:b812", "--http-port", std::to_string(port)}, 3200);
    app.join();
    CHECK(web.size() == 5);
    for (const auto& w : web) CHECK(w.substr(0, 3) == "403");
    CHECK(got.size() == 8 && got[1].substr(0, 3) == "409" && got[0].substr(0, 4) == "202 ");
    for (size_t i = 2; i < got.size(); i++) CHECK(got[i].substr(0, 3) == "400");
    const auto t = texts();
    CHECK(t.size() == 10 && t[0].size() == 7 && t[0][0] == kCmdSet && std::string(t[0].begin() + 2, t[0].end()) == "rec=1");
    CHECK(!t.empty() && got[0] == "202 " + std::to_string(t[0][1]) + "\n");
    CHECK(g_said == -50);  // WIRE §5: the played camera's frames all come at that
    CHECK(r.has("\"set\":{\"a\":\"1\",\"b\":\"-2\"}") && r.has("\"txq\":0") && !r.has("\"txt\"") && r.has("\"lost\":0.00"));
    g_alone = false;
    const Result m = run(dir, {"--adapter", "0bda:b812", "--mute"}, 1200);  // beside the linked one: its tags are not ours
    CHECK(!m.has("\"set\"") && m.has("\"lost\":0.00"));
    g_alone = true;
    std::thread quiet([] { ms_sleep(1000), g_settings = false; });
    const Result q = run(dir, {"--adapter", "0bda:b812"}, 7800);  // the camera falls silent on its settings: not shown for ever
    quiet.join();
    CHECK(q.sets > 60 && q.sets < 145 && !q.has("\"set\""));
    g_alone = false, g_texts.clear();
  }
  }
  for (const char* f : {"/link_id", "/channel", "/cap"}) unlink((std::string(dir) + f).c_str());
  unlink(psk.c_str());
  CHECK(rmdir(dir) == 0);
  return check_done("ground_run");
}
