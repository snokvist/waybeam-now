// SPDX-License-Identifier: GPL-2.0-or-later
#include "state.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <random>

namespace now {
namespace {

// The text without one trailing newline; nullopt if anything else is off.
std::optional<std::string> value_of(std::string t) {
  if (!t.empty() && t.back() == '\n') t.pop_back();
  if (t.empty() || t.size() > 8) return std::nullopt;
  return t;
}

std::optional<std::string> read_file(const std::string& path) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return std::nullopt;
  char b[32];
  const ssize_t n = ::read(fd, b, sizeof b);
  ::close(fd);
  if (n < 0) return std::nullopt;
  return std::string(b, size_t(n));
}

bool mkdirs(const std::string& dir, std::string* err) {
  for (size_t i = 1; i <= dir.size(); i++) {
    if (i < dir.size() && dir[i] != '/') continue;
    const std::string p = dir.substr(0, i);
    if (::mkdir(p.c_str(), 0755) != 0 && errno != EEXIST) {
      if (err) *err = p + ": " + std::strerror(errno);
      return false;
    }
  }
  return true;
}

bool write_file(const std::string& dir, const char* name, const std::string& text, std::string* err) {
  if (!mkdirs(dir, err)) return false;
  const std::string path = dir + "/" + name, tmp = dir + "/." + name + ".tmp";
  auto fail = [&](const std::string& what) {
    if (err) *err = what + ": " + std::strerror(errno);
    return false;
  };
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0) return fail(tmp);
  const bool ok = ::write(fd, text.data(), text.size()) == ssize_t(text.size()) && ::fsync(fd) == 0;
  ::close(fd);
  if (!ok) {
    const int e = errno;
    ::unlink(tmp.c_str());
    errno = e;
    return fail(tmp);
  }
  if (::rename(tmp.c_str(), path.c_str()) != 0) return fail(path);
  const int dfd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);  // the rename itself
  if (dfd >= 0) {
    ::fsync(dfd);
    ::close(dfd);
  }
  return true;
}

}  // namespace

bool valid_channel(unsigned ch) {
  for (uint8_t c : kChannels)
    if (c == ch) return true;
  return false;
}

std::optional<uint16_t> parse_link_id(const std::string& text) {
  const auto t = value_of(text);
  if (!t || t->size() != 4) return std::nullopt;
  unsigned long v = 0;
  for (char c : *t) {
    const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    if (d < 0) return std::nullopt;
    v = v * 16 + unsigned(d);
  }
  if (v == 0) return std::nullopt;
  return uint16_t(v);
}

std::optional<uint8_t> parse_channel(const std::string& text) {
  const auto t = value_of(text);
  if (!t || t->size() > 3) return std::nullopt;
  unsigned v = 0;
  for (char c : *t) {
    if (c < '0' || c > '9') return std::nullopt;
    v = v * 10 + unsigned(c - '0');
  }
  if (!valid_channel(v)) return std::nullopt;
  return uint8_t(v);
}

std::optional<uint16_t> read_link_id(const std::string& dir, bool* bad) {
  const auto t = read_file(dir + "/link_id");
  if (!t) return std::nullopt;
  const auto v = parse_link_id(*t);
  if (!v && bad) *bad = true;
  return v;
}

std::optional<uint8_t> read_channel(const std::string& dir, bool* bad) {
  const auto t = read_file(dir + "/channel");
  if (!t) return std::nullopt;
  const auto v = parse_channel(*t);
  if (!v && bad) *bad = true;
  return v;
}

bool write_link_id(const std::string& dir, uint16_t id, std::string* err) {
  char b[8];
  std::snprintf(b, sizeof b, "%04x\n", id);
  return write_file(dir, "link_id", b, err);
}

bool write_channel(const std::string& dir, uint8_t ch, std::string* err) {
  return write_file(dir, "channel", std::to_string(ch) + "\n", err);
}

uint16_t draw_link_id() {
  std::random_device rd;  // the kernel's generator, as draw_epoch
  uint16_t v = 0;
  while (v == 0) v = uint16_t(rd());
  return v;
}

}  // namespace now
