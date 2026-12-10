// SPDX-License-Identifier: GPL-2.0-or-later
#include "now/sockets.h"

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace now {

namespace {

bool is_abstract(const std::string& path) { return !path.empty() && path[0] == '@'; }

// A path, or "@name": the abstract name `name` (Linux; no file, gone when
// the socket closes). The length is exact: an abstract name's trailing
// bytes are part of it, and waybeam_venc's unix:// sends to exactly these.
bool fill_addr(const std::string& path, sockaddr_un* a, socklen_t* len) {
  std::memset(a, 0, sizeof *a);
  a->sun_family = AF_UNIX;
  if (path.size() < (is_abstract(path) ? 2u : 1u) || path.size() >= sizeof a->sun_path) return false;
  std::memcpy(a->sun_path, path.data(), path.size());
  if (is_abstract(path)) a->sun_path[0] = '\0';
  *len = socklen_t(offsetof(sockaddr_un, sun_path) + path.size() + (is_abstract(path) ? 0 : 1));
  return true;
}

// Is something bound at `path`? A connect() reaches a live socket;
// ECONNREFUSED means a file left by a process that is gone. Without a probe
// socket (out of fds or memory) nothing is known: treat it as live, never
// unlink, and say why in `probe_errno` (0 when the probe ran).
bool socket_is_live(const sockaddr_un& a, socklen_t len, int* probe_errno) {
  *probe_errno = 0;
  const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return *probe_errno = errno, true;
  const bool live = connect(fd, reinterpret_cast<const sockaddr*>(&a), len) == 0 || errno != ECONNREFUSED;
  close(fd);
  return live;
}

// "A.B.C.D:PORT", numeric IPv4, port 1..65535 without leading zeros.
bool parse_udp(const std::string& s, sockaddr_in* a) {
  const size_t colon = s.rfind(':');
  if (colon == std::string::npos || colon + 1 >= s.size() || colon + 6 < s.size() || s[colon + 1] == '0')
    return false;
  unsigned port = 0;
  for (size_t i = colon + 1; i < s.size(); i++) {
    if (s[i] < '0' || s[i] > '9') return false;
    port = port * 10 + unsigned(s[i] - '0');
  }
  if (port == 0 || port > 65535) return false;
  std::memset(a, 0, sizeof *a);
  a->sin_family = AF_INET;
  a->sin_port = htons(uint16_t(port));
  return inet_pton(AF_INET, s.substr(0, colon).c_str(), &a->sin_addr) == 1;
}

}  // namespace

bool DgramIn::bind(const std::string& path, std::string* err) {
  sockaddr_un a;
  socklen_t alen;
  if (fd_ >= 0 || !fill_addr(path, &a, &alen)) {
    *err = "socket path empty or too long: " + path;
    return false;
  }
  struct stat sb;
  if (!is_abstract(path) && lstat(path.c_str(), &sb) == 0) {
    if (!S_ISSOCK(sb.st_mode)) {
      *err = path + " exists and is not a socket";
      return false;
    }
    int probe_errno;
    if (socket_is_live(a, alen, &probe_errno)) {
      *err = probe_errno ? path + " exists; cannot tell if it is in use: " + std::strerror(probe_errno)
                         : path + " is in use (another now_link?)";
      return false;
    }
    unlink(path.c_str());  // stale, from an earlier run
  }
  fd_ = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd_ < 0) {
    *err = std::string("socket: ") + std::strerror(errno);
    return false;
  }
  // An abstract name in use fails here with EADDRINUSE: nothing is stale.
  if (::bind(fd_, reinterpret_cast<sockaddr*>(&a), alen) != 0 ||
      (!is_abstract(path) && lstat(path.c_str(), &sb) != 0)) {
    *err = "bind " + path + ": " + std::strerror(errno) + (errno == EADDRINUSE ? " (another now_link?)" : "");
    close(fd_);
    fd_ = -1;
    return false;
  }
  path_ = path;
  ino_ = is_abstract(path) ? 0 : sb.st_ino;
  return true;
}

DgramIn::~DgramIn() {
  if (fd_ < 0) return;
  close(fd_);
  struct stat sb;
  if (!is_abstract(path_) && lstat(path_.c_str(), &sb) == 0 && sb.st_ino == ino_) unlink(path_.c_str());
}

long DgramIn::recv(uint8_t* buf, size_t cap) {
  // MSG_TRUNC: the return is the datagram's real length, so an oversize one
  // is seen and dropped by the caller rather than sent cut short.
  const ssize_t n = ::recv(fd_, buf, cap, MSG_DONTWAIT | MSG_TRUNC);
  if (n >= 0) return long(n);
  return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? kNone : kError;
}

DgramOut::DgramOut(std::string path) : path_(std::move(path)) {
  if (path_.empty()) return;
  int family = AF_UNIX;
  if (path_.compare(0, 6, "udp://") == 0) {
    auto* in = reinterpret_cast<sockaddr_in*>(&addr_);
    if (!parse_udp(path_.substr(6), in)) return;
    alen_ = sizeof *in;
    family = AF_INET;
  } else if ((path_[0] != '/' && path_[0] != '@') ||  // so a misspelt udp:// is not a file name
             !fill_addr(path_, reinterpret_cast<sockaddr_un*>(&addr_), &alen_)) {
    return;
  }
  fd_ = socket(family, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
}

DgramOut::~DgramOut() {
  if (fd_ >= 0) close(fd_);
}

DgramOut::Result DgramOut::send(const uint8_t* data, size_t len) {
  if (path_.empty()) return Result::Sent;
  if (fd_ < 0) {
    errors++;
    return Result::Error;
  }
  if (sendto(fd_, data, len, MSG_DONTWAIT | MSG_NOSIGNAL, reinterpret_cast<sockaddr*>(&addr_), alen_) >= 0) {
    sent++;
    return Result::Sent;
  }
  switch (errno) {
    case ENOENT:
    case ECONNREFUSED:
      absent++;
      return Result::Absent;
    case EAGAIN:
#if EAGAIN != EWOULDBLOCK
    case EWOULDBLOCK:
#endif
    case ENOBUFS:
      full++;
      return Result::Full;
    default:
      errors++;
      return Result::Error;
  }
}

int unix_max_dgram_qlen() {
  FILE* f = std::fopen("/proc/sys/net/unix/max_dgram_qlen", "r");
  if (!f) return -1;
  int v = -1;
  if (std::fscanf(f, "%d", &v) != 1) v = -1;
  std::fclose(f);
  return v;
}

bool set_unix_max_dgram_qlen(int v) {
  FILE* f = std::fopen("/proc/sys/net/unix/max_dgram_qlen", "w");
  if (!f) return false;
  const bool ok = std::fprintf(f, "%d\n", v) > 0;
  return std::fclose(f) == 0 && ok;
}

}  // namespace now
