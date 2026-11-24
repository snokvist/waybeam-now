// SPDX-License-Identifier: GPL-2.0-or-later
// now_link as a call (ARCHITECTURE D38): an app runs the link in-process.
#pragma once
#include <atomic>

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
