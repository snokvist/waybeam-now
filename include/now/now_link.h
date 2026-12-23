// SPDX-License-Identifier: GPL-2.0-or-later
// now_link as a call (ARCHITECTURE D38): an app runs the link in-process.
#pragma once
#include <csignal>

#include <atomic>
#include <string>

// Runs the link with the command line `argv` (as `now_link --help` lists it)
// until `stop` turns true or the link ends by itself (a pick, a lost
// channel); returns the program's exit status. `stop` must be false at the
// call. Output: stdout, stderr and the health port (/live). It runs again
// after it returns, with two limits: a wedged chip ends the process (§5.5),
// so an app runs it in a process of its own; and after an fd: adapter,
// libusb's device discovery stays off in the process (fd: from then on).
// With --tun-udp, only the first local sender is served: send first, and
// keep that socket for the run.
int now_link_run(int argc, char** argv, std::atomic<bool>& stop);

// The adapters, channels and modes an app may offer, as one JSON object
// (src/capabilities.h); what `now_link --capabilities` prints. No radio.
std::string now_link_capabilities();

// Bench (BENCH B3): with --mute-usr1, this end's receipts are off while it is
// nonzero. now_link's own main toggles it on SIGUSR1; an in-process caller
// installs no handler and leaves it 0.
extern volatile std::sig_atomic_t now_link_receipts_off;
