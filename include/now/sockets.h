// SPDX-License-Identifier: GPL-2.0-or-later
// The local interface (docs/ARCHITECTURE.md §7, D12): Unix datagram sockets,
// one per stream and direction, so a datagram carries no waybeam-now header.
//
// - An input socket is bound by the link at a configured path. A stale socket
//   file there (nobody bound to it) is replaced; a live one, or anything that
//   is not a socket, is refused. Applications send one datagram per frame.
// - An output is a configured path the link sends to, never waiting (§5.6):
//   a reader that is absent or full loses that datagram, counted here.
// - Either may be "@name": a Linux abstract socket name (no file; gone when
//   its socket closes). waybeam_venc's `unix://name` output sends to
//   "@name", so it feeds `--video-in @name` with no relay.
// - An output is an absolute path, "@name", or "udp://A.B.C.D:PORT" (IPv4,
//   numeric, no leading zeros in the port); anything else is refused, so a
//   misspelt scheme is not taken for a file name. UDP serves a reader that
//   only takes UDP, such as waybeam-hub's RTP input (D12). UDP cannot
//   tell an absent reader: those count as sent.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#include <sys/socket.h>

namespace now {

class DgramIn {
 public:
  static constexpr long kNone = -1, kError = -2;

  DgramIn() = default;
  // Closes, and unlinks the path only if it is still the socket this bound
  // (a successor may have replaced it).
  ~DgramIn();
  DgramIn(const DgramIn&) = delete;
  DgramIn& operator=(const DgramIn&) = delete;

  // Binds a non-blocking SOCK_DGRAM socket at `path`. False and *err on failure.
  bool bind(const std::string& path, std::string* err);
  int fd() const { return fd_; }

  // One datagram into buf: its true length (it may exceed `cap`: the excess
  // was truncated; 0 is an empty datagram), kNone if none is waiting, kError.
  long recv(uint8_t* buf, size_t cap);

 private:
  std::string path_;
  int fd_ = -1;
  unsigned long ino_ = 0;
};

class DgramOut {
 public:
  enum class Result : uint8_t { Sent, Absent, Full, Error };

  // An empty path: an output nobody configured; send() is then a no-op Sent.
  explicit DgramOut(std::string path);
  // False if the path is malformed or the socket could not be made; send()
  // then returns Error. Checked at startup.
  bool ok() const { return path_.empty() || fd_ >= 0; }
  ~DgramOut();
  DgramOut(const DgramOut&) = delete;
  DgramOut& operator=(const DgramOut&) = delete;

  Result send(const uint8_t* data, size_t len);

  uint64_t sent = 0, absent = 0, full = 0, errors = 0;

 private:
  std::string path_;
  int fd_ = -1;
  sockaddr_storage addr_{};
  socklen_t alen_ = 0;
};

// net.unix.max_dgram_qlen (§7): a receiving socket's queue depth, read when
// the socket is created. -1 if it cannot be read; set returns false if it
// cannot be written (not root, or a read-only /proc).
int unix_max_dgram_qlen();
bool set_unix_max_dgram_qlen(int v);

}  // namespace now
