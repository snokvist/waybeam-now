// SPDX-License-Identifier: GPL-2.0-or-later
// The local interface (docs/ARCHITECTURE.md §7, D12): Unix datagram sockets,
// one per stream and direction, so a datagram carries no waybeam-now header.
//
// - An input socket is bound by the link at a configured path (an existing
//   socket file there is replaced). Applications send one datagram per frame.
// - An output is a configured path the link sends to, never waiting (§5.6):
//   a reader that is absent or full loses that datagram, counted here.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace now {

// Binds a non-blocking SOCK_DGRAM socket at `path`. -1 and *err on failure.
// Refuses to replace a path that exists and is not a socket.
int bind_dgram_in(const std::string& path, std::string* err);

// Receives one datagram into buf. Returns its true length (it may exceed
// `cap`: the excess was truncated), 0 if none is waiting, -1 on error.
long recv_dgram(int fd, uint8_t* buf, size_t cap);

class DgramOut {
 public:
  enum class Result : uint8_t { Sent, Absent, Full, Error };

  // An empty path: an output nobody configured; send() is then a no-op Sent.
  explicit DgramOut(std::string path);
  ~DgramOut();
  DgramOut(const DgramOut&) = delete;
  DgramOut& operator=(const DgramOut&) = delete;

  Result send(const uint8_t* data, size_t len);

  uint64_t sent = 0, absent = 0, full = 0, errors = 0;

 private:
  std::string path_;
  int fd_ = -1;
};

// net.unix.max_dgram_qlen (§7): a receiving socket's queue depth, read when
// the socket is created. -1 if it cannot be read.
int unix_max_dgram_qlen();

}  // namespace now
