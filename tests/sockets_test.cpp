// SPDX-License-Identifier: GPL-2.0-or-later
// ARCHITECTURE §7 local interface, headless: binding (stale replaced, live
// and non-socket refused, cleanup that spares a successor), round trip,
// oversize and empty datagrams, and the never-waiting output.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstddef>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "check.h"
#include "now/radio.h"
#include "now/sockets.h"

using namespace now;

// A plain bound socket, as another process would hold.
static int raw_bound(const std::string& p) {
  const int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
  sockaddr_un a{};
  a.sun_family = AF_UNIX;
  std::memcpy(a.sun_path, p.data(), p.size());
  bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
  return fd;
}

static bool exists(const std::string& p) {
  struct stat sb;
  return lstat(p.c_str(), &sb) == 0;
}

int main() {
  char tmpl[] = "/tmp/now_sockets_test.XXXXXX";
  const char* dir = mkdtemp(tmpl);
  CHECK(dir != nullptr);
  if (!dir) return check_done("sockets");
  const std::string in = std::string(dir) + "/in", out = std::string(dir) + "/out";
  std::string err;
  std::vector<uint8_t> buf(1421), d(1400, 7), big(2000, 9);

  // A live socket is refused; a stale file (its owner gone, as after
  // _exit) is replaced; cleanup spares a successor's file at the same path.
  {
    DgramIn first;
    CHECK(first.bind(in, &err));
    DgramIn second;
    CHECK(!second.bind(in, &err) && err.find("in use") != std::string::npos);
  }
  CHECK(!exists(in));  // first cleaned up its own file
  // Out of fds, the probe cannot run: the live socket's file is left alone.
  {
    DgramIn first;
    CHECK(first.bind(in, &err));
    rlimit was{};
    getrlimit(RLIMIT_NOFILE, &was);
    const int lowest = dup(first.fd());  // the next fd: a limit of it leaves none free
    close(lowest);
    rlimit none = was;
    none.rlim_cur = rlim_t(lowest);
    CHECK(setrlimit(RLIMIT_NOFILE, &none) == 0);
    DgramIn second;
    const bool bound = second.bind(in, &err);
    setrlimit(RLIMIT_NOFILE, &was);
    CHECK(!bound && exists(in) && err.find("cannot tell") != std::string::npos);
  }
  CHECK(!exists(in));
  {
    const int raw = raw_bound(in);  // a process that died: file left behind
    close(raw);
    CHECK(exists(in));
    DgramIn after;
    CHECK(after.bind(in, &err));
  }
  {
    auto old = std::make_unique<DgramIn>();
    CHECK(old->bind(in, &err));
    unlink(in.c_str());              // a successor replaced the path...
    const int succ = raw_bound(in);  // ...with its own socket
    old.reset();
    CHECK(exists(in));  // the successor's file survives old's cleanup
    close(succ);
    unlink(in.c_str());
  }
  // Not a socket: refused, untouched. Too long: refused.
  const std::string file = std::string(dir) + "/file";
  std::ofstream(file) << "x";
  {
    DgramIn f;
    CHECK(!f.bind(file, &err) && !err.empty());
    struct stat sb;
    CHECK(stat(file.c_str(), &sb) == 0 && S_ISREG(sb.st_mode));
    DgramIn l;
    CHECK(!l.bind(std::string(200, 'a'), &err));
  }

  {
    DgramIn rx;
    CHECK(rx.bind(in, &err));
    CHECK(rx.recv(buf.data(), buf.size()) == DgramIn::kNone);  // without blocking
    // Round trip; an oversize datagram reports its real length; an empty one
    // is a datagram of length 0, not "none".
    DgramOut to_in(in);
    CHECK(to_in.send(d.data(), d.size()) == DgramOut::Result::Sent);
    CHECK(to_in.send(big.data(), big.size()) == DgramOut::Result::Sent);
    CHECK(to_in.send(d.data(), 0) == DgramOut::Result::Sent);
    CHECK(rx.recv(buf.data(), buf.size()) == 1400 && buf[0] == 7);
    CHECK(rx.recv(buf.data(), buf.size()) == 2000);
    CHECK(rx.recv(buf.data(), buf.size()) == 0);
    CHECK(rx.recv(buf.data(), buf.size()) == DgramIn::kNone);
  }

  // Outputs: absent (no file), absent (a dead reader's file), full, none.
  {
    DgramOut to_out(out);
    CHECK(to_out.send(d.data(), d.size()) == DgramOut::Result::Absent && to_out.absent == 1);
    close(raw_bound(out));  // the reader died; its file stays (ECONNREFUSED)
    CHECK(to_out.send(d.data(), d.size()) == DgramOut::Result::Absent && to_out.absent == 2);
    unlink(out.c_str());
    DgramIn reader;
    CHECK(reader.bind(out, &err));
    int sent = 0, full = 0;
    for (int i = 0; i < 2000 && !full; i++) {
      const auto r = to_out.send(d.data(), d.size());
      sent += r == DgramOut::Result::Sent;
      full += r == DgramOut::Result::Full;
    }
    CHECK(sent > 0 && full == 1 && to_out.full == 1);
    DgramOut none("");
    CHECK(none.send(d.data(), d.size()) == DgramOut::Result::Sent && none.sent == 0);
  }

  // Abstract names ("@name"): what waybeam_venc's unix://name sends to,
  // addressed exactly as its output_socket.c does (sun_path[0] 0, the name,
  // exact length). In use is refused; closing frees the name; no file.
  {
    const std::string name = "now-test-" + std::to_string(getpid());
    {
      DgramIn in_a;
      CHECK(in_a.bind("@" + name, &err));
      DgramIn twin;
      CHECK(!twin.bind("@" + name, &err));
      sockaddr_un a{};
      a.sun_family = AF_UNIX;
      std::memcpy(a.sun_path + 1, name.data(), name.size());
      const socklen_t len = socklen_t(offsetof(sockaddr_un, sun_path) + 1 + name.size());
      const int venc = socket(AF_UNIX, SOCK_DGRAM, 0);
      CHECK(sendto(venc, big.data(), 1412, 0, reinterpret_cast<sockaddr*>(&a), len) == 1412);
      close(venc);
      CHECK(in_a.recv(buf.data(), buf.size()) == 1412);
      DgramOut to_a("@" + name);
      CHECK(to_a.send(d.data(), 5) == DgramOut::Result::Sent && in_a.recv(buf.data(), buf.size()) == 5);
      DgramOut longer("@" + name + "x");  // a different name, not a prefix match
      CHECK(longer.send(d.data(), 5) == DgramOut::Result::Absent);
    }
    DgramIn again;
    CHECK(again.bind("@" + name, &err));  // freed on close
    DgramIn empty;
    CHECK(!empty.bind("@", &err));
  }

  // UDP outputs: to a bound receiver on loopback; malformed specs refused
  // up front; no reader is not detectable (sent).
  {
    const int rx_udp = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in la{};
    la.sin_family = AF_INET;
    la.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t ll = sizeof la;
    CHECK(::bind(rx_udp, reinterpret_cast<sockaddr*>(&la), sizeof la) == 0);
    CHECK(getsockname(rx_udp, reinterpret_cast<sockaddr*>(&la), &ll) == 0);
    const unsigned port = ntohs(la.sin_port);
    DgramOut to_udp("udp://127.0.0.1:" + std::to_string(port));
    CHECK(to_udp.ok() && to_udp.send(big.data(), 1412) == DgramOut::Result::Sent && to_udp.sent == 1);
    CHECK(recv(rx_udp, buf.data(), buf.size(), MSG_DONTWAIT | MSG_TRUNC) == 1412 && buf[0] == 9);
    close(rx_udp);
    // The reader closed: the same socket still says sent (unconnected, so the
    // ICMP port-unreachable is never reported), and keeps saying it.
    for (int i = 0; i < 3; i++) {
      CHECK(to_udp.send(d.data(), 10) == DgramOut::Result::Sent);
      usleep(20000);
    }
    for (const char* bad : {"udp://", "udp://127.0.0.1", "udp://127.0.0.1:", "udp://127.0.0.1:0",
                            "udp://127.0.0.1:65536", "udp://127.0.0.1:5x00", "udp://localhost:5600",
                            "udp://127.0.0.1:0005600", "udp://127.0.0.1:05600", "udp://:5600",
                            "udp:/127.0.0.1:5600", "UDP://127.0.0.1:5600", "tcp://127.0.0.1:5600",
                            "relative/path"}) {
      DgramOut o(bad);
      CHECK(!o.ok() && o.send(d.data(), 10) == DgramOut::Result::Error);
    }
    DgramOut edge("udp://10.0.0.1:65535");
    CHECK(edge.ok());
    DgramOut too_long("@" + std::string(200, 'x'));
    CHECK(!too_long.ok());
  }

  unlink(file.c_str());
  rmdir(dir);
  {  // D38: an adapter by usbfs fd, as Android hands it over.
    AdapterSpec a;
    CHECK(parse_adapter_spec("fd:5", &a) && a.fd == 5 && a.vid == 0 && a.pid == 0 && format_adapter_spec(a) == "fd:5");
    for (const char* bad : {"fd:", "fd:x", "fd:-1", "fd:5@1-2", "fd:5:6", "fd:99999999999"})
      CHECK(!parse_adapter_spec(bad, &a));
    // A PCIe card by its address.
    CHECK(parse_adapter_spec("pci:0000:03:00.0", &a) && a.pci == "0000:03:00.0" && !a.pci_direct && a.fd == -1 &&
          format_adapter_spec(a) == "pci:0000:03:00.0");
    CHECK(parse_adapter_spec("pci-direct:0000:0a:00.1", &a) && a.pci == "0000:0a:00.1" && a.pci_direct &&
          format_adapter_spec(a) == "pci-direct:0000:0a:00.1");
    for (const char* bad : {"pci:", "pci:03:00.0", "pci:0000:03:00:0", "pci:0000:03:00.0x", "pci:../../../etc", "pci-direct:", "pci-direct"})
      CHECK(!parse_adapter_spec(bad, &a));
    CHECK(parse_adapter_spec("1234:5678", &a) && a.pci.empty() && a.fd == -1 && a.vid == 0x1234 && format_adapter_spec(a) == "1234:5678");
  }
  return check_done("sockets");
}
