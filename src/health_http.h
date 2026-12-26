// SPDX-License-Identifier: GPL-2.0-only
// The link health page (operator, 2026-11-21): now_link serves its latest
// per-second report over HTTP.
//   GET /health  the last per-second line, as JSON
//   GET /live    a small snapshot every 50 ms: running totals and the last
//                per-second verdict (keys in src/now_link.cpp); the page
//                takes the differences
//   GET /scan    the last scan (D31), as JSON
//   POST ...     handed to the on_post() handler (the ground's scan, pick, jump,
//                ear, mode and camera settings; either end's TX power; a camera's own mode, D43)
//   GET /        one page that polls /live and graphs it
// No authentication (operator ruling: the page is on the ground's own LAN);
// a camera takes POSTs from 127.0.0.1 only (D43), its settings CGI's way in.
// It runs on its own thread, one connection at a time with short timeouts,
// and reads only the strings last published, so a slow or stuck client
// cannot stall the radio threads; a POST handler must not block either.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace now {

inline constexpr uint16_t kHealthHttpPort = 8093;  // coordination protocols/port-registry.md

struct HttpReply {
  const char* status = "404 Not Found";
  std::string body = "not found\n";
};

class HealthHttp {
 public:
  HealthHttp() = default;
  HealthHttp(const HealthHttp&) = delete;
  HealthHttp& operator=(const HealthHttp&) = delete;
  ~HealthHttp() { stop(); }

  // Listen on port, on 127.0.0.1 only when local (D38: the page of a link
  // inside an app), else on every address; port 0: on none. false + err when it
  // cannot bind. The thread, and on_tick with it, runs in every case.
  bool start(uint16_t port, bool local, std::string* err);
  void publish(std::string json);       // /health
  void publish_live(std::string json);  // /live
  void publish_scan(std::string json);  // /scan
  // Called on the server thread with the request target ("/pick?a=1"), whether
  // the peer is 127.0.0.1 itself (D43), and whether the request is marked: it
  // has the header `X-Waybeam: 1`, which no web page of another origin can send
  // (its browser asks first, and gets a 404), and its Host is an IPv4 address,
  // localhost or *.local. Set before start().
  void on_post(std::function<HttpReply(const std::string& target, bool loopback, bool marked)> f) { post_ = std::move(f); }
  // Called on the server thread, between requests, at least every 200 ms or so. Set before start().
  void on_tick(std::function<void()> f) { tick_ = std::move(f); }
  void stop();

 private:
  bool listen(uint16_t port, bool local, std::string* err);
  void serve();
  int fd_ = -1;
  std::atomic<bool> stop_{false};
  std::thread th_;
  std::mutex mu_;
  std::string json_ = "{}", live_ = "{}", scan_ = "{\"state\":\"idle\",\"hits\":[]}";
  std::function<HttpReply(const std::string&, bool, bool)> post_;
  std::function<void()> tick_;
};

}  // namespace now
