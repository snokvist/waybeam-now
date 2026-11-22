// SPDX-License-Identifier: GPL-2.0-or-later
// The synced jump without the radio (D32): arming, the earliest deadline, and
// the commit-or-revert rule both ends share.
#include "check.h"
#include "../src/jump.h"

using namespace now;
using S = SyncedJump::State;
using A = SyncedJump::Act;

int main() {
  constexpr uint64_t ms = 1000, s = 1000000;

  // Ground: announce from Idle only; due kAnnounceUs later; the wait is clamped to it.
  {
    SyncedJump j;
    CHECK(j.announce(44, 10 * s) && j.state() == S::Armed && j.channel() == 44);
    CHECK(!j.announce(52, 10 * s) && j.channel() == 44);
    CHECK(j.wait_us(10 * s, 20 * ms) == 20 * ms && j.wait_us(10 * s + SyncedJump::kAnnounceUs - 5 * ms, 20 * ms) == 5 * ms);
    CHECK(j.tick(10 * s + SyncedJump::kAnnounceUs - 1, true) == A::None);
    CHECK(j.tick(10 * s + SyncedJump::kAnnounceUs, true) == A::Retune);
  }

  // Camera: arms on the first JUMP; a repeat only ever brings the deadline
  // forward; another channel is ignored.
  {
    SyncedJump j;
    j.heard(44, 400, 1 * s);  // due at 1.4 s
    CHECK(j.state() == S::Armed && j.deadline_us() == 1 * s + 400 * ms);
    j.heard(44, 450, 1 * s + 50 * ms);  // implies 1.5 s: a delayed frame, kept at 1.4 s
    CHECK(j.deadline_us() == 1 * s + 400 * ms);
    j.heard(44, 300, 1 * s + 60 * ms);  // implies 1.36 s: tightened
    CHECK(j.deadline_us() == 1 * s + 360 * ms);
    j.heard(52, 10, 1 * s + 70 * ms);
    CHECK(j.channel() == 44 && j.deadline_us() == 1 * s + 360 * ms);
  }

  // Commit: a receipt captured after the retune with heard_ago <= 1, then the
  // link up kCommitUs since it.
  {
    SyncedJump j;
    j.heard(44, 0, 0);
    CHECK(j.tick(1 * s, true) == A::Retune);
    j.retuned(true, 1 * s);
    CHECK(j.state() == S::Trial);
    j.receipt(1 * s - 1, 0);  // queued before the retune: the old channel's
    CHECK(j.tick(1 * s + SyncedJump::kCommitUs, true) == A::None);
    j.receipt(1 * s + 100 * ms, 2);  // the peer does not hear this end yet
    CHECK(j.tick(1 * s + 100 * ms + SyncedJump::kCommitUs, true) == A::None);
    j.receipt(2 * s, 1);
    j.receipt(2 * s + 500 * ms, 0);  // later good receipts do not move the start
    CHECK(j.tick(2 * s + SyncedJump::kCommitUs - 1, true) == A::None);
    CHECK(j.tick(2 * s + SyncedJump::kCommitUs, true) == A::Commit && j.state() == S::Idle);
  }

  // The link going down, or the peer losing this end, starts the 2 s again.
  {
    SyncedJump j;
    j.heard(44, 0, 0);
    j.tick(0, true);
    j.retuned(true, 0);
    j.receipt(1 * s, 0);
    CHECK(j.tick(2 * s, false) == A::None);  // down: the good run is over
    CHECK(j.tick(1 * s + SyncedJump::kCommitUs, true) == A::None);
    j.receipt(3 * s, 0);
    j.receipt(4 * s, 5);
    CHECK(j.tick(3 * s + SyncedJump::kCommitUs, true) == A::None);
  }

  // Revert: no commit within kRevertUs of the retune; a refused retune at once.
  {
    SyncedJump j;
    j.heard(44, 0, 0);
    j.tick(0, true);
    j.retuned(true, 1 * s);
    CHECK(j.tick(1 * s + SyncedJump::kRevertUs - 1, true) == A::None);
    CHECK(j.tick(1 * s + SyncedJump::kRevertUs, true) == A::Revert && j.state() == S::Idle);
    CHECK(j.heard(52, 0, 20 * s) && !j.heard(52, 0, 20 * s));  // armed once
    CHECK(j.tick(20 * s, true) == A::Retune);
    j.retuned(false, 20 * s);
    CHECK(j.state() == S::Idle);
  }
  return check_done("jump");
}
