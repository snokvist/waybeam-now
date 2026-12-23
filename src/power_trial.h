// SPDX-License-Identifier: GPL-2.0-or-later
// A TX power on trial (ARCHITECTURE D51), without the radio: the power goes
// back by itself unless somebody keeps it, so a camera whose new power does not
// reach the ground, or whose settings helper dies, is not lost.
//
// - Back at the deadline, always.
// - A lower power, also as soon as the link is down, except while a jump has
//   it down by design. A higher one is not: a flap is why it was asked for.
// - Once it is due it stays due, and cannot be kept, until it was applied.
// - A trial started during another keeps the first one's way back.
// Nothing is written here: a restart comes up on the conf's power.
// Pure; not thread-safe. Times in ms.
#pragma once
#include <cstdint>
#include <optional>

namespace now {

class PowerTrial {
 public:
  static constexpr int kMaxS = 60;
  bool on() const { return on_; }
  // `qdb` was applied for `s` seconds; `was`: the power before it.
  void start(int qdb, int was, int s, uint64_t now) {
    if (!on_) back_ = was;
    qdb_ = qdb;
    lower_ = qdb < back_;
    due_ = false;
    until_ = now + uint64_t(s) * 1000;
    on_ = true;
  }
  void at_most(int qdb) { back_ = back_ > qdb ? qdb : back_; }  // a limit set meanwhile
  void end() { on_ = false; }  // gone back, or another power set for good
  // The ground keeps `qdb`. false: not the one on trial, or too late.
  bool keep(int qdb, uint64_t now) {
    if (!on_ || due_ || now >= until_ || qdb != qdb_) return false;
    on_ = false;
    return true;
  }
  // The power to go back to, until end() says it was applied.
  std::optional<int> due(uint64_t now, bool link_up, bool jumping) {
    if (!on_) return std::nullopt;
    due_ = due_ || now >= until_ || (lower_ && !link_up && !jumping);
    return due_ ? std::optional<int>(back_) : std::nullopt;
  }

 private:
  bool on_ = false, lower_ = false, due_ = false;
  int qdb_ = 0, back_ = 0;
  uint64_t until_ = 0;
};

}  // namespace now
