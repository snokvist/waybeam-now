// SPDX-License-Identifier: GPL-2.0-or-later
// The now_link program: SIGINT and SIGTERM stop the run (D38: now_link_run);
// with --mute-usr1 (bench), SIGUSR1 turns this end's receipts off and on.
#include <signal.h>
#include <string.h>

#include <atomic>

#include "now/now_link.h"

namespace {
std::atomic<bool> g_stop{false};
void on_signal(int) { g_stop = true; }
void on_usr1(int) { now_link_receipts_off = !now_link_receipts_off; }
}  // namespace

int main(int argc, char** argv) {
  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);
  for (int i = 1; i < argc; i++)
    if (!strcmp(argv[i], "--mute-usr1")) signal(SIGUSR1, on_usr1);
  return now_link_run(argc, argv, g_stop);
}
