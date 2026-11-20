// SPDX-License-Identifier: GPL-2.0-or-later
#include "now/sockets.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace now {

namespace {

bool fill_addr(const std::string& path, sockaddr_un* a) {
  std::memset(a, 0, sizeof *a);
  a->sun_family = AF_UNIX;
  if (path.empty() || path.size() >= sizeof a->sun_path) return false;
  std::memcpy(a->sun_path, path.data(), path.size());
  return true;
}

}  // namespace

int bind_dgram_in(const std::string& path, std::string* err) {
  sockaddr_un a;
  if (!fill_addr(path, &a)) {
    *err = "socket path empty or too long: " + path;
    return -1;
  }
  struct stat sb;
  if (lstat(path.c_str(), &sb) == 0) {
    if (!S_ISSOCK(sb.st_mode)) {
      *err = path + " exists and is not a socket";
      return -1;
    }
    unlink(path.c_str());  // a stale socket from an earlier run
  }
  const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    *err = std::string("socket: ") + std::strerror(errno);
    return -1;
  }
  if (bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
    *err = "bind " + path + ": " + std::strerror(errno);
    close(fd);
    return -1;
  }
  return fd;
}

long recv_dgram(int fd, uint8_t* buf, size_t cap) {
  // MSG_TRUNC: the return is the datagram's real length, so an oversize one
  // is seen and dropped by the caller rather than sent cut short.
  const ssize_t n = recv(fd, buf, cap, MSG_DONTWAIT | MSG_TRUNC);
  if (n >= 0) return long(n);
  return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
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
  if (fd_ < 0 || !fill_addr(path_, &a)) {
    errors++;
    return Result::Error;
  }
  if (sendto(fd_, data, len, MSG_DONTWAIT | MSG_NOSIGNAL, reinterpret_cast<sockaddr*>(&a), sizeof a) >= 0) {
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
