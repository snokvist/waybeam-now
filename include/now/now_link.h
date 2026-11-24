// SPDX-License-Identifier: GPL-2.0-or-later
// now_link as a call (ARCHITECTURE D38): an app runs the link in-process.
#pragma once
#include <atomic>

// Runs the link with the command line `argv` (as `now_link --help` lists it)
// until `stop` turns true, or the link ends by itself (a pick, a lost
// channel). Returns the exit status the program would give. `stop` must be
// false at the call. Output stays on stdout and stderr; stats are on the
// health port (/live). A wedged chip still ends the process (§5.5, _exit):
// an app runs it in a process of its own. Runs again after it returns.
int now_link_run(int argc, char** argv, std::atomic<bool>& stop);
