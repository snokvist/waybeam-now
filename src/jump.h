// SPDX-License-Identifier: GPL-2.0-only
// The synced jump (ARCHITECTURE D32), without the radio: when both ends
// retune, and whether the new channel is kept. The ground announces "channel
// X in kAnnounceMs"; the camera arms on the first authentic JUMP and keeps
// the earliest deadline any repeat implies. At the deadline both retune; then
// the same rule on both ends:
//
// - Commit (write X to the state directory) once a receipt captured after the
//   retune says the peer hears this end (heard_ago <= 1) and the link has held
//   since, for kCommitUs: receipts no more than kAliveUs apart, and none that
//   says the peer has not heard this end for that long (a link-down's rule,
//   sender.h). That last part keeps the ends together when one direction is dead:
//   the first receipts here may speak of what was heard before the retune. A
//   heard_ago in between changes nothing: the two ends judge opposite
//   directions, so to start over on a short gap would split them wherever this
//   end is heard badly. Nor does a camera's early link-down, which its ground
//   does not have.
// - Otherwise revert to the stored channel kRevertUs after the retune, but not
//   in the middle of such a run: the peer's may have begun a moment sooner.
// Neither rule helps when an end stops in the last kAliveUs before the other's
// commit or cannot write what it keeps, or on a link that is barely there or
// fades in the trial: one end may keep what the other gives up. Then the scan
// finds the camera.
//
// A mode of the other channel width (MODE, WIRE §4) goes the same way: the
// channel stays, the width and the mode change together, and what is kept is
// the mode (camera) and the width (ground).
//
// The caller (now_link's main thread) does the radio and the files. Pure; not
// thread-safe. Times in host monotonic µs.
#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>

#include "now/sender.h"

namespace now {

class SyncedJump {
 public:
  static constexpr uint64_t kAnnounceUs = 500000;  // the ground's countdown
  static constexpr uint64_t kCommitUs = 2000000;
  static constexpr uint64_t kRevertUs = 10000000;
  static constexpr uint64_t kAliveUs = 1000000;  // as a ground's link-down
  enum class State : uint8_t { Idle, Armed, Trial };
  enum class Act : uint8_t { None, Retune, Commit, Revert };

  State state() const { return state_; }
  uint8_t channel() const { return ch_; }  // the target, while not Idle
  std::optional<uint8_t> mode() const { return mode_; }  // the mode it changes to; none: a channel jump
  uint64_t deadline_us() const { return deadline_; }

  // Ground: the user's jump. false unless Idle.
  bool announce(uint8_t ch, uint64_t now, std::optional<uint8_t> mode = {}) {
    if (state_ != State::Idle) return false;
    arm(ch, now + kAnnounceUs, mode);
    return true;
  }
  // Camera: an authentic JUMP captured at `t`. Arms from Idle (true); in
  // Armed, a repeat for the same target only brings the deadline forward;
  // anything else is ignored.
  bool heard(uint8_t ch, uint16_t ms_left, uint64_t t, std::optional<uint8_t> mode = {}) {
    const uint64_t d = t + uint64_t(ms_left) * 1000;
    if (state_ == State::Idle) return arm(ch, d, mode), true;
    if (state_ == State::Armed && ch == ch_ && mode == mode_) deadline_ = std::min(deadline_, d);
    return false;
  }
  // A receipt from the peer, captured at `t`.
  void receipt(uint64_t t, uint8_t heard_ago) {
    if (state_ != State::Trial || t < retuned_) return;  // queued before the retune: the old channel's
    if (good_since_ && t > last_ + kAliveUs) good_since_ = 0;
    last_ = t;
    if (heard_ago > Sender::kHeardAgoMax) good_since_ = 0;
    if (heard_ago <= 1 && !good_since_) good_since_ = t;
  }
  // Once per main-loop pass. Retune: tune to channel() now, then retuned().
  // Commit / Revert: back to Idle; the caller keeps the channel, or tunes to
  // the stored one.
  Act tick(uint64_t now) {
    if (state_ == State::Armed) return now >= deadline_ ? Act::Retune : Act::None;
    if (state_ != State::Trial) return Act::None;
    if (good_since_ && now > last_ + kAliveUs) good_since_ = 0;
    if (good_since_ && now >= good_since_ + kCommitUs) return end(Act::Commit);
    if (!good_since_ && now >= retuned_ + kRevertUs) return end(Act::Revert);
    return Act::None;
  }
  // The retune to channel() returned at `now`; a refused one ends the jump
  // (the caller goes back).
  void retuned(bool ok, uint64_t now) {
    state_ = ok ? State::Trial : State::Idle;
    retuned_ = now;
    good_since_ = 0;
  }
  // How long the caller may wait before tick() is due.
  uint64_t wait_us(uint64_t now, uint64_t cap) const {
    if (state_ != State::Armed) return cap;
    return std::min(cap, deadline_ > now ? deadline_ - now : 0);
  }

 private:
  void arm(uint8_t ch, uint64_t deadline, std::optional<uint8_t> mode) {
    state_ = State::Armed;
    ch_ = ch;
    mode_ = mode;
    deadline_ = deadline;
  }
  Act end(Act a) {
    state_ = State::Idle;
    return a;
  }
  State state_ = State::Idle;
  uint8_t ch_ = 0;
  std::optional<uint8_t> mode_;
  uint64_t deadline_ = 0, retuned_ = 0, good_since_ = 0, last_ = 0;
};

}  // namespace now
