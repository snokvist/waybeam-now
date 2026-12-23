// SPDX-License-Identifier: GPL-2.0-or-later
// now_link's own loop as a ground, on a radio that is not one: this file's
// Adapter replaces src/radio.cpp's (see CMakeLists.txt). It plays a camera
// that another ground is linked to and counts what now_link hands it. A
// view-only ground (--mute) must hand it nothing and say what it hears.
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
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
static std::atomic<bool> g_receipts{true};  // the camera's receipts
static std::atomic<bool> g_alone{false};    // no other ground: the camera hears now_link instead
static std::atomic<uint8_t> g_cam_key{0};   // xored into the camera's key: not 0, another key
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
  // Video every 2 ms, control for the other ground every 20, a receipt every 26.
  void run() {
    LinkConfig c;
    Psk key = test_psk();
    key[0] ^= g_cam_key;
    c.link_id = g_cfg.link_id, c.psk = key, c.epoch = 11, c.ctl_nonce = 5;
    Link camera(c);
    c.role = 1, c.epoch = 22, c.ctl_nonce = 6;
    Link other(c);
    Handover h;
    for (int n = 0; !stop; n++) {
      const uint64_t ms = now_us() / 1000;
      if (n % 13 == 0) {
        std::deque<std::vector<uint8_t>> heard;
        if (g_alone) {
          std::lock_guard<std::mutex> lk(mu);
          heard.swap(sent);
        } else {
          heard.push_back(other.receipt_frame());
        }
        for (const auto& g : heard) camera.on_frame(g.data(), g.size(), ms);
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
std::unique_ptr<Adapter> Adapter::open(const AdapterSpec&, const RadioCfg& cfg, Logger_t, std::string*) {
  g_cfg = cfg;
  return std::unique_ptr<Adapter>(new Adapter);
}
bool Adapter::bring_up(std::string*) {
  impl_->cam = std::thread([im = impl_.get()] { im->run(); });
  return true;
}
void Adapter::stop() {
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
bool Adapter::send(const devourer::TxMode&, const uint8_t* mpdu, size_t len) {
  std::lock_guard<std::mutex> lk(impl_->mu);
  impl_->sent.emplace_back(mpdu, mpdu + len);
  return g_sent++, true;
}
size_t Adapter::send_batch(const Tx* f, size_t n) {
  for (size_t i = 0; i < n; i++) send(f[i].mode, f[i].mpdu, f[i].len);
  return n;
}
void Adapter::set_tx_report_sink(std::function<void(const devourer::TxReport&)>) {}
void Adapter::set_scan(bool) {}
bool Adapter::retune(uint8_t, bool, std::string*) { return true; }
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
bool Adapter::be_access() const { return true; }
std::optional<int> Adapter::set_txpwr_qdb(int qdb) { return qdb; }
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

struct Result {
  int rc = -1, sent = 0, live = 0, up = 0, stmts = 0, stmt_up = 0;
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
  g_sent = 0, g_receipts = true;
  std::atomic<bool> stop{false};
  std::thread app([&] {
    socklen_t len;
    const sockaddr_un ctl = name(tag + "-ctl", &len), vid = name(tag + "-vid", &len);  // names of one length
    char b[4096];
    for (int t = 0; t < ms; t += 5) {
      ssize_t n;
      while ((n = recv(live, b, sizeof b, MSG_DONTWAIT)) > 0) {
        r.last.assign(b, size_t(n));
        r.live++, r.up += r.has("\"up\":true");
      }
      while ((n = recv(stmt, b, sizeof b, MSG_DONTWAIT)) > 0) {
        now_statement s;
        if (now_statement_decode(reinterpret_cast<uint8_t*>(b), size_t(n), &s)) r.stmts++, r.stmt_up += s.link_up;
      }
      (void)!sendto(live, "hello", 5, MSG_DONTWAIT, reinterpret_cast<const sockaddr*>(&ctl), len);
      (void)!sendto(live, "hello", 5, MSG_DONTWAIT, reinterpret_cast<const sockaddr*>(&vid), len);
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

int main() {
  char tmpl[] = "/tmp/ground_run_test.XXXXXX";
  const char* dir = mkdtemp(tmpl);
  CHECK(dir != nullptr);
  if (!dir) return check_done("ground_run");
  const std::string psk = std::string(dir) + "/psk";
  std::ofstream(psk) << "000102030405060708090a0b0c0d0e0f\n";
  chmod(psk.c_str(), 0600);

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
  // The range as the radio gets it: the chip's longest, and --aifs over it.
  run(dir, {"--adapter", "0e8d:7612", "--range-km", "20"}, 50);
  CHECK(g_cfg.aifs_us == 151);
  run(dir, {"--adapter", "0bda:b812", "--range-km", "20", "--aifs", "60"}, 50);
  CHECK(g_cfg.aifs_us == 60);

  unlink(psk.c_str());
  CHECK(rmdir(dir) == 0);
  return check_done("ground_run");
}
