// SPDX-License-Identifier: GPL-2.0-or-later
// The event lines (src/line_out.h): in order and whole while they are read,
// and neither print() nor the destructor waits for a reader that stopped.
#include <unistd.h>

#include <chrono>
#include <string>

#include "../src/line_out.h"
#include "check.h"

using namespace now;

static std::string read_all(int fd) {
  std::string s;
  char b[4096];
  for (ssize_t n; (n = read(fd, b, sizeof b)) > 0;) s.append(b, size_t(n));
  return s;
}

static long ms_since(std::chrono::steady_clock::time_point t) {
  return long(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count());
}

int main() {
  {  // Read: every line, in order, the last ones too (the destructor waits for them).
    int p[2];
    CHECK(pipe(p) == 0);
    std::string want;
    {
      LineOut out(p[1]);
      for (int i = 0; i < 40; i++) {
        out.print("{\"n\":%d,\"s\":\"%s\"}\n", i, "x");
        want += "{\"n\":" + std::to_string(i) + ",\"s\":\"x\"}\n";
      }
    }
    close(p[1]);
    CHECK(read_all(p[0]) == want);
    close(p[0]);
  }

  {  // Not read: the pipe fills and the writer blocks, but no caller does.
    int p[2];
    CHECK(pipe(p) == 0);
    const std::string big(3000, 'a');
    const auto t0 = std::chrono::steady_clock::now();
    {
      LineOut out(p[1]);
      for (int i = 0; i < 2000; i++) out.print("%s\n", big.c_str());
      CHECK(ms_since(t0) < 400);
    }
    CHECK(ms_since(t0) < 400 + LineOut::kCloseMs + 500);
    // Closing the reader would SIGPIPE the thread left blocked: exit does it.
  }
  return check_done("line_out");
}
