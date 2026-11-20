// SPDX-License-Identifier: GPL-2.0-or-later
#include "now/sockets.h"

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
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
// ECONNREFUSED means a file left by a process that is gone.
bool socket_is_live(const sockaddr_un& a, socklen_t len) {
  const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return false;
  const bool live = connect(fd, reinterpret_cast<const sockaddr*>(&a), len) == 0 || errno != ECONNREFUSED;
  close(fd);
  return live;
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
    if (socket_is_live(a, alen)) {
      *err = path + " is in use (another now_link?)";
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
  if (!path_.empty()) fd_ = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
}

DgramOut::~DgramOut() {
  if (fd_ >= 0) close(fd_);
}

DgramOut::Result DgramOut::send(const uint8_t* data, size_t len) {
  if (path_.empty()) return Result::Sent;
  sockaddr_un a;
  socklen_t alen;
  if (fd_ < 0 || !fill_addr(path_, &a, &alen)) {
    errors++;
    return Result::Error;
  }
  if (sendto(fd_, data, len, MSG_DONTWAIT | MSG_NOSIGNAL, reinterpret_cast<sockaddr*>(&a), alen) >= 0) {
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

}  // namespace now
