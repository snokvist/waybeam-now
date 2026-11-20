// SPDX-License-Identifier: GPL-2.0-or-later
// ARCHITECTURE §7 local interface, headless: binding, round trip, oversize
// detection, and the never-waiting output (absent and full readers).
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "check.h"
#include "now/sockets.h"

using namespace now;

int main() {
  char tmpl[] = "/tmp/now_sockets_test.XXXXXX";
  const char* dir = mkdtemp(tmpl);
  CHECK(dir != nullptr);
  if (!dir) return check_done("sockets");
  const std::string in = std::string(dir) + "/in", out = std::string(dir) + "/out";
  std::string err;

  // Bind, and a second bind over the stale socket file works.
  int fd = bind_dgram_in(in, &err);
  CHECK(fd >= 0);
  close(fd);
  fd = bind_dgram_in(in, &err);
  CHECK(fd >= 0);
  // A path that is a regular file is refused, not replaced.
  const std::string file = std::string(dir) + "/file";
  std::ofstream(file) << "x";
  CHECK(bind_dgram_in(file, &err) < 0 && !err.empty());
  struct stat sb;
  CHECK(stat(file.c_str(), &sb) == 0 && S_ISREG(sb.st_mode));
  CHECK(bind_dgram_in(std::string(200, 'a'), &err) < 0);  // longer than sun_path

  // Nothing waiting: 0, without blocking.
  std::vector<uint8_t> buf(1421);
  CHECK(recv_dgram(fd, buf.data(), buf.size()) == 0);

  // Round trip, and an oversize datagram reports its real length.
  DgramOut to_in(in);
  std::vector<uint8_t> d(1400, 7), big(2000, 9);
  CHECK(to_in.send(d.data(), d.size()) == DgramOut::Result::Sent);
  CHECK(to_in.send(big.data(), big.size()) == DgramOut::Result::Sent);
  CHECK(recv_dgram(fd, buf.data(), buf.size()) == 1400 && buf[0] == 7);
  CHECK(recv_dgram(fd, buf.data(), buf.size()) == 2000);
  CHECK(recv_dgram(fd, buf.data(), buf.size()) == 0);

  // Absent reader: counted, never waits.
  DgramOut to_out(out);
  CHECK(to_out.send(d.data(), d.size()) == DgramOut::Result::Absent && to_out.absent == 1);
  // A reader that never reads: the queue fills, then Full, never waits.
  const int rfd = bind_dgram_in(out, &err);
  CHECK(rfd >= 0);
  int sent = 0, full = 0;
  for (int i = 0; i < 2000 && !full; i++) {
    const auto r = to_out.send(d.data(), d.size());
    sent += r == DgramOut::Result::Sent;
    full += r == DgramOut::Result::Full;
  }
  CHECK(sent > 0 && full == 1 && to_out.full == 1);
  // An unconfigured output is a no-op.
  DgramOut none("");
  CHECK(none.send(d.data(), d.size()) == DgramOut::Result::Sent && none.sent == 0);

  close(fd);
  close(rfd);
  unlink(in.c_str());
  unlink(out.c_str());
  unlink(file.c_str());
  rmdir(dir);
  return check_done("sockets");
}
