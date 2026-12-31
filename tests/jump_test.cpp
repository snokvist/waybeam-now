// SPDX-License-Identifier: GPL-2.0-only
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
    CHECK(j.tick(10 * s + SyncedJump::kAnnounceUs - 1) == A::None);
    CHECK(j.tick(10 * s + SyncedJump::kAnnounceUs) == A::Retune);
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

  // To a mode of the other width: the mode is the target's too, so a repeat of
  // another target, a channel jump's or another mode's, changes nothing.
  {
    SyncedJump j;
    CHECK(j.announce(44, 0, uint8_t(5)) && j.channel() == 44 && j.mode() == uint8_t(5));
    SyncedJump k;
    CHECK(k.heard(44, 400, 1 * s, uint8_t(5)) && k.mode() == uint8_t(5));
    k.heard(44, 10, 1 * s), k.heard(44, 10, 1 * s, uint8_t(3));
    CHECK(k.deadline_us() == 1 * s + 400 * ms);
    k.heard(44, 350, 1 * s, uint8_t(5));
    CHECK(k.deadline_us() == 1 * s + 350 * ms);
    SyncedJump c;
    c.heard(52, 0, 0);
    CHECK(!c.mode());
  }

  // Commit: a receipt captured after the retune with heard_ago <= 1, then the
  // link up kCommitUs since it.
  {
    SyncedJump j;
    j.heard(44, 0, 0);
    CHECK(j.tick(1 * s) == A::Retune);
    j.retuned(true, 1 * s);
    CHECK(j.state() == S::Trial);
    j.receipt(1 * s - 1, 0);  // queued before the retune: the old channel's
    CHECK(j.tick(1 * s + SyncedJump::kCommitUs) == A::None);
    j.receipt(1 * s + 100 * ms, 2);  // the peer does not hear this end yet
    CHECK(j.tick(1 * s + 100 * ms + SyncedJump::kCommitUs) == A::None);
    j.receipt(4 * s, 1);
    j.receipt(4 * s + 900 * ms, 0), j.receipt(5 * s + 800 * ms, 0);  // later good receipts do not move the start
    CHECK(j.tick(4 * s + SyncedJump::kCommitUs - 1) == A::None);
    CHECK(j.tick(4 * s + SyncedJump::kCommitUs) == A::Commit && j.state() == S::Idle);
  }

  // A second without a receipt starts the 2 s again; less does not.
  {
    SyncedJump j;
    j.heard(44, 0, 0);
    j.tick(0);
    j.retuned(true, 0);
    j.receipt(1 * s, 0);
    j.receipt(2 * s, 3);
    CHECK(j.tick(1 * s + SyncedJump::kCommitUs - 1) == A::None);
    CHECK(j.tick(3 * s + 1) == A::None);  // nothing for over a second: the good run is over
    j.receipt(4 * s, 0);
    j.receipt(5 * s, 0);
    CHECK(j.tick(4 * s + SyncedJump::kCommitUs - 1) == A::None && j.tick(4 * s + SyncedJump::kCommitUs) == A::Commit);
  }

  // Heard for the first time just before the way back is due: the run is
  // finished, as the peer's is, which began a moment sooner or later. It dies: back.
  for (const bool dies : {false, true}) {
    SyncedJump j;
    j.heard(44, 0, 0);
    j.tick(0);
    j.retuned(true, 0);
    const uint64_t t0 = SyncedJump::kRevertUs - 50 * ms;
    j.receipt(t0, 0);
    CHECK(j.tick(SyncedJump::kRevertUs) == A::None);
    if (dies) {
      CHECK(j.tick(t0 + SyncedJump::kAliveUs) == A::None && j.tick(t0 + SyncedJump::kAliveUs + 1) == A::Revert);
      continue;
    }
    for (int k = 1; k < 20; k++) j.receipt(t0 + uint64_t(k) * 100 * ms, 0);
    CHECK(j.tick(t0 + SyncedJump::kCommitUs) == A::Commit);
  }

  // The peer missing this end for a while does not (D32: the link staying up
  // is the rule): the peer judges the other direction and commits, so to start
  // over here would leave the two ends on different channels.
  {
    SyncedJump j;
    j.heard(44, 0, 0);
    j.tick(0);
    j.retuned(true, 0);
    j.receipt(1 * s, 0);
    for (int k = 1; k < 20; k++) j.receipt(1 * s + uint64_t(k) * 100 * ms, uint8_t(k % 7));
    CHECK(j.tick(1 * s + SyncedJump::kCommitUs - 1) == A::None);
    CHECK(j.tick(1 * s + SyncedJump::kCommitUs) == A::Commit);
  }

  // One direction dead: the peer's first receipts still speak of what it heard before the
  // retune (0, 1), then count up. It goes back, so this end must too. A gap under a second does not.
  for (const int most : {40, 255}) {
    SyncedJump j;
    j.heard(44, 0, 0);
    j.tick(0);
    j.retuned(true, 0);
    A a = A::None;
    uint64_t t = 0;
    for (int k = 0; a == A::None && t < 11 * s; k++) {
      t = uint64_t(k + 1) * 25 * ms;
      j.receipt(t, uint8_t(k % (most + 1)));
      if (most == 255 && k > 255) j.receipt(t, 255);
      a = j.tick(t);
    }
    CHECK(most == 40 ? a == A::Commit && t == 25 * ms + SyncedJump::kCommitUs : a == A::Revert && t == SyncedJump::kRevertUs);
  }

  // Revert: no commit within kRevertUs of the retune; a refused retune at once.
  {
    SyncedJump j;
    j.heard(44, 0, 0);
    j.tick(0);
    j.retuned(true, 1 * s);
    CHECK(j.tick(1 * s + SyncedJump::kRevertUs - 1) == A::None);
    CHECK(j.tick(1 * s + SyncedJump::kRevertUs) == A::Revert && j.state() == S::Idle);
    CHECK(j.heard(52, 0, 20 * s) && !j.heard(52, 0, 20 * s));  // armed once
    CHECK(j.tick(20 * s) == A::Retune);
    j.retuned(false, 20 * s);
    CHECK(j.state() == S::Idle);
  }
  return check_done("jump");
}
