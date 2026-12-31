// SPDX-License-Identifier: GPL-2.0-only
// D38: now_link_run returns and runs again in the same process. A run that
// fails at the radio (no such adapter) must leave no fd behind, the
// --tun-udp socket included, which it opens before the radio.
#include <arpa/inet.h>
#include <dirent.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <fstream>
#include <initializer_list>
#include <string>
#include <vector>

#include "../src/health_http.h"
#include "check.h"
#include "now/now_link.h"

static int open_fds() {
  int n = 0;
  if (DIR* d = opendir("/proc/self/fd")) {
    while (readdir(d)) n++;
    closedir(d);
  }
  return n;
}

// A loopback UDP port that is free now, and whether it can be bound.
static bool bind_port(uint16_t* port) {
  const int s = socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = htons(*port);
  socklen_t l = sizeof a;
  const bool ok = s >= 0 && bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 &&
                  getsockname(s, reinterpret_cast<sockaddr*>(&a), &l) == 0;
  if (ok) *port = ntohs(a.sin_port);
  if (s >= 0) close(s);
  return ok;
}

// Whether a TCP connect to addr:port is accepted.
static bool reaches(const char* addr, uint16_t port) {
  const int s = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  inet_pton(AF_INET, addr, &a.sin_addr);
  const bool ok = s >= 0 && connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0;
  if (s >= 0) close(s);
  return ok;
}

// A POST from src (a loopback address) to 127.0.0.1:port; the reply's first line.
static std::string post_from(const char* src, uint16_t port, const char* target) {
  const int s = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  inet_pton(AF_INET, src, &a.sin_addr);
  std::string line;
  if (s >= 0 && bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) {
    a.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    const std::string req = std::string("POST ") + target + " HTTP/1.0\r\n\r\n";
    char buf[256] = {};
    if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 && send(s, req.data(), req.size(), 0) > 0 &&
        recv(s, buf, sizeof buf - 1, MSG_WAITALL) > 0)
      line = std::string(buf, std::strcspn(buf, "\r\n"));
  }
  if (s >= 0) close(s);
  return line;
}

int main() {
  // D38 --http-local: 127.0.0.2 is loopback too, but only a page on every
  // address answers there.
  for (const bool local : {false, true}) {
    now::HealthHttp h;
    std::string err;
    uint16_t hp = 0;
    for (uint16_t p = 18093; p < 18193 && !hp; p++)
      if (h.start(p, local, &err)) hp = p;
    CHECK(hp != 0);
    CHECK(reaches("127.0.0.1", hp));
    CHECK(reaches("127.0.0.2", hp) == !local);
  }
  {  // D43: a POST handler learns whether the peer is 127.0.0.1 itself
    now::HealthHttp h;
    std::string err, seen;
    std::mutex seen_mu;  // written on the server thread
    h.on_post([&](const std::string& t, bool loopback, bool marked) {
      std::lock_guard<std::mutex> lk(seen_mu);
      seen = t + (loopback ? " lo" : " other") + (marked ? " marked" : "");
      return now::HttpReply{"200 OK", "ok\n"};
    });
    uint16_t hp = 0;
    for (uint16_t p = 18193; p < 18293 && !hp; p++)
      if (h.start(p, false, &err)) hp = p;
    CHECK(hp != 0);
    now::HealthHttp again;  // a taken port, then none: the thread of the first is put away
    CHECK(!again.start(hp, false, &err) && again.start(0, false, &err));
    auto saw = [&] { std::lock_guard<std::mutex> lk(seen_mu); return seen; };  // the reply came after the write
    CHECK(post_from("127.0.0.1", hp, "/mode?kbps=12000") == "HTTP/1.1 200 OK" && saw() == "/mode?kbps=12000 lo");
    CHECK(post_from("127.0.0.2", hp, "/txpwr?qdb=-40") == "HTTP/1.1 200 OK" && saw() == "/txpwr?qdb=-40 other");
  }
  char tmpl[] = "/tmp/now_link_test.XXXXXX";
  const char* dir = mkdtemp(tmpl);
  CHECK(dir != nullptr);
  if (!dir) return check_done("now_link");
  const std::string psk = std::string(dir) + "/psk";
  std::ofstream(psk) << "000102030405060708090a0b0c0d0e0f\n";
  chmod(psk.c_str(), 0600);  // now_link refuses a key others can read
  uint16_t port = 0;
  CHECK(bind_port(&port));
  const std::string ps = std::to_string(port);
  const char* argv[] = {"now_link", "--role", "1", "--adapter", "0bad:0bad", "--state", dir, "--psk", psk.c_str(),
                        "--tun-udp", ps.c_str(), "--http-port", "0"};
  const int argc = int(sizeof argv / sizeof argv[0]);
  std::atomic<bool> stop{false};
  const int fds = open_fds();
  for (int run = 0; run < 2; run++) {
    CHECK(now_link_run(argc, const_cast<char**>(argv), stop) == 2);  // the radio: no such adapter
    CHECK(open_fds() == fds);
    CHECK(bind_port(&port));  // the --tun-udp socket was closed
  }
  CHECK(!stop);
  // Refused before anything opens (usage, 64): --tun-udp is the ground's,
  // needs the key, excludes --tun, takes a port; fd: and VID:PID never mix.
  auto refused = [&](std::initializer_list<const char*> extra) {
    std::vector<const char*> a = {"now_link", "--adapter", "0bad:0bad", "--state", dir};
    a.insert(a.end(), extra.begin(), extra.end());
    return now_link_run(int(a.size()), const_cast<char**>(a.data()), stop) == 64;
  };
  const char* k = psk.c_str();
  // The role has no default: a ground started as a camera would draw a link id
  // and keep it. A number is a number, whole.
  CHECK(refused({}));
  for (const char* r : {"", "2", "-1", "1x", "Ground", "gnd"}) CHECK(refused({"--role", r}));
  CHECK(access((std::string(dir) + "/link_id").c_str(), F_OK) != 0);
  CHECK(!refused({"--role", "ground"}));
  CHECK(refused({"--role", "ground", "--cw", "0"}) && refused({"--role", "camera", "--range-km", "5"}));
  for (const char* v : {"-12dB", "low", "- 4"}) CHECK(refused({"--role", "1", "--txpwr-qdb", v}));
  for (const char* v : {"-48", "0", "", "auto", "-48dB", "-48 ", "low"}) CHECK(!refused({"--role", "0", "--txpwr-qdb", v}));
  for (const char* v : {"x", "-1", "65536", ""}) CHECK(refused({"--role", "1", "--http-port", v}));
  for (const char* v : {"x", "-1", ""}) CHECK(refused({"--role", "1", "--tx-report", v}));
  CHECK(refused({"--role", "1", "--channel"}) && refused({"--role", "1", "--chanel", "36"}));
  for (const char* h : {"--help", "-h"}) {
    const char* a[] = {"now_link", h};
    CHECK(now_link_run(2, const_cast<char**>(a), stop) == 0);
  }
  CHECK(refused({"--role", "0", "--psk", k, "--tun-udp", "14550"}));
  CHECK(refused({"--role", "1", "--tun-udp", "14550"}));
  CHECK(refused({"--role", "1", "--psk", k, "--tun", "--tun-udp", "14550"}));
  for (const char* p : {"0", "65536", "12abc", ""}) CHECK(refused({"--role", "1", "--psk", k, "--tun-udp", p}));
  CHECK(refused({"--role", "1", "--ear", "fd:4"}));
  // A PCIe card is the ground's only; as the ground it gets as far as the open.
  for (const char* c : {"pci:0000:ff:1f.7", "pci-direct:0000:ff:1f.7"}) {
    CHECK(refused({"--role", "0", "--adapter", c}));
    CHECK(!refused({"--role", "1", "--adapter", c}));
  }
  CHECK(!refused({"--role", "1", "--home", "4"}));  // D45: an older conf's --home still starts (ignored)
  CHECK(!refused({"--role", "1", "--no-stbc"}));  // D26
  CHECK(!refused({"--role", "0", "--ldpc"}));
  CHECK(!refused({"--role", "0", "--no-ldpc"}));
  CHECK(refused({"--role", "1", "--ldpc"}) && refused({"--role", "1", "--no-ldpc"}));  // D53: about the video a camera sends
  // D47: a ground takes --aifs only; each value has its range; --cw is 2^k - 1.
  CHECK(refused({"--role", "1", "--cw", "0"}));
  CHECK(refused({"--role", "1", "--fast-edca", "0"}));
  CHECK(refused({"--role", "1", "--aifs", "148", "--cw", "15"}));
  for (const char* v : {"256", "-1", "25us", ""}) CHECK(refused({"--role", "1", "--aifs", v}));
  CHECK(refused({"--role", "0", "--aifs", "256"}));
  for (const char* v : {"2", "1022", "1024", "-1", "x"}) CHECK(refused({"--role", "0", "--cw", v}));
  CHECK(refused({"--role", "0", "--cw"}));  // no value
  for (const char* v : {"128", "-1", "x"}) CHECK(refused({"--role", "0", "--fast-edca", v}));
  CHECK(!refused({"--role", "1", "--aifs", "148"}));
  CHECK(!refused({"--role", "1", "--aifs", "255"}));
  // The same as a range in km: a ground's, 0..20.
  for (const char* v : {"21", "-1", "15km", ""}) CHECK(refused({"--role", "1", "--range-km", v}));
  CHECK(refused({"--role", "0", "--range-km", "15"}));
  for (const char* v : {"0", "15", "20"}) CHECK(!refused({"--role", "1", "--range-km", v}));
  CHECK(!refused({"--role", "1", "--range-km", "15", "--aifs", "43"}));
  // --capabilities stands alone and needs no adapter.
  const char* caps[] = {"now_link", "--capabilities"};
  CHECK(now_link_run(2, const_cast<char**>(caps), stop) == 0);
  CHECK(now_link_capabilities().starts_with("{\"features\":["));
  CHECK(refused({"--role", "1", "--capabilities"}));
  CHECK(!refused({"--role", "0", "--aifs", "0", "--cw", "0", "--fast-edca", "0"}));
  CHECK(!refused({"--role", "0", "--aifs", "16", "--cw", "1023", "--fast-edca", "127"}));
  CHECK(!refused({"--role", "0", "--shared-channel"}));
  CHECK(!refused({"--role", "1", "--fast-ack"}));  // D48
  CHECK(open_fds() == fds);
  unlink(psk.c_str());
  unlink((std::string(dir) + "/link_id").c_str());  // a run saves the id it drew
  CHECK(rmdir(dir) == 0);
  return check_done("now_link");
}
