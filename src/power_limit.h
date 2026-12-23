// SPDX-License-Identifier: GPL-2.0-or-later
// A camera's TX power when its link is lost (ARCHITECTURE D52, draft), without
// the radio: the operator's limit instead of the chosen power, so a low power
// set near home does not keep a craft out of reach.
//
// - No limit set: the chosen power, always (as before D52).
// - Link lost: the limit, at once. Back on the chosen power once the link has
//   been up kHoldMs without a break.
// - Lost again within kAgainMs of going back down: the chosen power does not
//   carry this link. The limit then, until a power is set.
// Pure; not thread-safe. Times in ms.
#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>

namespace now {

class PowerLimit {
 public:
  static constexpr uint64_t kHoldMs = 30000, kAgainMs = 60000;

  void set(std::optional<int> qdb) { max_ = qdb; }
  std::optional<int> max() const { return max_; }
  bool allows(int qdb) const { return !max_ || qdb <= *max_; }
  // A power was set by somebody: it applies, and is tried afresh.
  void chosen() { up_ = stay_ = false, down_ms_ = 0; }
  // At the limit because the link is or was lost.
  bool raised() const { return max_ && up_; }

  // The power to transmit at now.
  int want(int chosen, bool lost, uint64_t now) {
    if (!max_) return chosen;
    if (lost) {
      if (!up_ && down_ms_ && now - down_ms_ < kAgainMs) stay_ = true;
      up_ = true;
      since_ = 0;
    } else if (up_ && !stay_) {
      if (!since_) since_ = now;
      if (now - since_ >= kHoldMs) up_ = false, down_ms_ = now;
    }
    return up_ ? *max_ : std::min(chosen, *max_);
  }

 private:
  std::optional<int> max_;
  bool up_ = false, stay_ = false;
  uint64_t since_ = 0;    // the link up without a break since; 0: not
  uint64_t down_ms_ = 0;  // last back on the chosen power; 0: not since it was set
};

}  // namespace now
