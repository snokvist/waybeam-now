// SPDX-License-Identifier: GPL-2.0-or-later
// Minimal test harness: failures print, a summary line ends the run, the exit
// code is the failure count (capped).
#pragma once
#include <cstdio>

static int g_fails = 0, g_checks = 0;
#define CHECK(c)                                                         \
  do {                                                                   \
    g_checks++;                                                          \
    if (!(c)) {                                                          \
      std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);            \
      g_fails++;                                                         \
    }                                                                    \
  } while (0)

inline int check_done(const char* name) {
  std::printf("%s: %d/%d passed\n", name, g_checks - g_fails, g_checks);
  return g_fails > 100 ? 100 : g_fails;
}
