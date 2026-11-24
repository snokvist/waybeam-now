// SPDX-License-Identifier: GPL-2.0-or-later
// D38: now_link_run returns and runs again in the same process. A run that
// fails at the radio (no such adapter) must leave no fd behind, the
// --tun-udp socket included, which it opens before the radio.
#include <dirent.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <fstream>
#include <string>

#include "check.h"
#include "now/now_link.h"

static int open_fds() {
  int n = 0;
  if (DIR* d = opendir("/proc/self/fd")) {
    while (readdir(d)) n++;
    closedir(d);
  }
  return n;
}

// A loopback UDP port that is free now, and whether it can be bound.
static bool bind_port(uint16_t* port) {
  const int s = socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = htons(*port);
  socklen_t l = sizeof a;
  const bool ok = s >= 0 && bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 &&
                  getsockname(s, reinterpret_cast<sockaddr*>(&a), &l) == 0;
  if (ok) *port = ntohs(a.sin_port);
  if (s >= 0) close(s);
  return ok;
}

int main() {
  char tmpl[] = "/tmp/now_link_test.XXXXXX";
  const char* dir = mkdtemp(tmpl);
  CHECK(dir != nullptr);
  if (!dir) return check_done("now_link");
  const std::string psk = std::string(dir) + "/psk";
  std::ofstream(psk) << "000102030405060708090a0b0c0d0e0f\n";
  chmod(psk.c_str(), 0600);  // now_link refuses a key others can read
  uint16_t port = 0;
  CHECK(bind_port(&port));
  const std::string ps = std::to_string(port);
  const char* argv[] = {"now_link", "--role", "1", "--adapter", "0bad:0bad", "--state", dir, "--psk", psk.c_str(),
                        "--tun-udp", ps.c_str(), "--http-port", "0"};
  const int argc = int(sizeof argv / sizeof argv[0]);
  std::atomic<bool> stop{false};
  const int fds = open_fds();
  for (int run = 0; run < 2; run++) {
    CHECK(now_link_run(argc, const_cast<char**>(argv), stop) == 2);  // the radio: no such adapter
    CHECK(open_fds() == fds);
    CHECK(bind_port(&port));  // the --tun-udp socket was closed
  }
  CHECK(!stop);
  unlink(psk.c_str());
  rmdir(dir);
  return check_done("now_link");
}
