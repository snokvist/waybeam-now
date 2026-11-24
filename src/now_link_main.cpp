// SPDX-License-Identifier: GPL-2.0-or-later
// The now_link program: SIGINT and SIGTERM stop the run (D38: now_link_run).
#include <signal.h>

#include <atomic>

#include "now/now_link.h"

namespace {
std::atomic<bool> g_stop{false};
void on_signal(int) { g_stop = true; }
}  // namespace

int main(int argc, char** argv) {
  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);
  return now_link_run(argc, argv, g_stop);
}
