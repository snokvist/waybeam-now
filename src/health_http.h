// SPDX-License-Identifier: GPL-2.0-or-later
// The link health page (operator, 2026-11-21): now_link serves its latest
// per-second report over HTTP.
//   GET /health  the last per-second line, as JSON
//   GET /live    a small snapshot every 250 ms: running totals and the last
//                per-second verdict (keys in src/now_link.cpp); the page
//                takes the differences
//   GET /        one page that polls /live and graphs it
// Read-only, no authentication. It runs on its own thread, one connection at
// a time with short timeouts, and reads only the string publish() last set,
// so a slow or stuck client cannot stall the radio threads.
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace now {

inline constexpr uint16_t kHealthHttpPort = 8093;  // coordination protocols/port-registry.md

class HealthHttp {
 public:
  HealthHttp() = default;
  HealthHttp(const HealthHttp&) = delete;
  HealthHttp& operator=(const HealthHttp&) = delete;
  ~HealthHttp() { stop(); }

  // Listen on 0.0.0.0:port. false + err when the port cannot be bound.
  bool start(uint16_t port, std::string* err);
  void publish(std::string json);       // /health
  void publish_live(std::string json);  // /live
  void stop();

 private:
  void serve();
  int fd_ = -1;
  std::atomic<bool> stop_{false};
  std::thread th_;
  std::mutex mu_;
  std::string json_ = "{}", live_ = "{}";
};

}  // namespace now
