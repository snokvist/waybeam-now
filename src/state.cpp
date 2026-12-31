// SPDX-License-Identifier: GPL-2.0-only
#include "state.h"

#include "now/link.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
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

// The file's value through `parse`; nullopt when absent, and `bad` when its
// content does not parse.
template <class T>
std::optional<T> read_value(const std::string& dir, const char* name, std::optional<T> (*parse)(const std::string&),
                            bool* bad) {
  const auto t = read_file(dir + "/" + name);
  if (!t) return std::nullopt;
  const auto v = parse(*t);
  if (!v && bad) *bad = true;
  return v;
}

std::string id_text(uint16_t id) {
  char b[8];
  std::snprintf(b, sizeof b, "%04x\n", id);
  return b;
}

// Digits only, all of them (no prefix, no space), in `base`.
std::optional<unsigned> whole_number(const std::string& t, int base) {
  unsigned v = 0;
  const auto r = std::from_chars(t.data(), t.data() + t.size(), v, base);
  if (r.ec != std::errc() || r.ptr != t.data() + t.size()) return std::nullopt;  // unsigned: no sign either
  return v;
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
  const auto v = whole_number(*t, 16);
  if (!v || *v == 0) return std::nullopt;
  return uint16_t(*v);
}

std::optional<uint8_t> parse_channel(const std::string& text) {
  const auto t = value_of(text);
  if (!t || t->size() > 3) return std::nullopt;
  const auto v = whole_number(*t, 10);
  if (!v || !valid_channel(*v)) return std::nullopt;
  return uint8_t(*v);
}

std::optional<bool> parse_width(const std::string& text) {
  const auto t = value_of(text);
  if (t && *t == "10") return true;
  if (t && *t == "20") return false;
  return std::nullopt;
}

std::optional<uint8_t> parse_cap(const std::string& text) {
  const auto t = value_of(text);
  if (t && *t == "auto") return NOW_MODE_AUTO;  // D46
  if (t && *t == "auto60") return NOW_MODE_AUTO60;
  const auto v = t ? whole_number(*t, 10) : std::nullopt;
  for (uint8_t m = 0; v && *v && m < kNumModes; m++)
    if (kModes[m].cap_kbps == *v) return m;
  return std::nullopt;
}

std::string mode_text(uint8_t mode) {
  return mode == NOW_MODE_AUTO      ? "auto"
         : mode == NOW_MODE_AUTO60 ? "auto60"
                                    : std::to_string(kModes[mode].cap_kbps);
}

std::string mode_json(uint8_t mode) { return now_mode_auto(mode) ? "\"" + mode_text(mode) + "\"" : mode_text(mode); }

std::optional<uint16_t> read_link_id(const std::string& dir, bool* bad) {
  return read_value<uint16_t>(dir, "link_id", parse_link_id, bad);
}
std::optional<uint8_t> read_channel(const std::string& dir, bool* bad) {
  return read_value<uint8_t>(dir, "channel", parse_channel, bad);
}
std::optional<bool> read_width(const std::string& dir, bool* bad) {
  return read_value<bool>(dir, "width", parse_width, bad);
}

std::optional<uint8_t> read_mode(const std::string& dir, bool* bad) {
  return read_value<uint8_t>(dir, "cap", parse_cap, bad);
}

bool write_link_id(const std::string& dir, uint16_t id, std::string* err) {
  return write_file(dir, "link_id", id_text(id), err);
}

bool write_channel(const std::string& dir, uint8_t ch, std::string* err) {
  return write_file(dir, "channel", std::to_string(ch) + "\n", err);
}

bool write_width(const std::string& dir, bool narrow, std::string* err) {
  return write_file(dir, "width", narrow ? "10\n" : "20\n", err);
}

bool write_mode(const std::string& dir, uint8_t mode, std::string* err) {
  return write_file(dir, "cap", mode_text(mode) + "\n", err);
}

bool write_pick(const std::string& dir, uint8_t ch, uint16_t id, bool narrow, std::string* err) {
  const auto old_id = read_link_id(dir, nullptr);
  const auto old_width = read_width(dir, nullptr);
  if (!write_link_id(dir, id, err)) return false;
  const bool width = write_width(dir, narrow, err);
  if (width && write_channel(dir, ch, err)) return true;
  // The id first, the channel last: undo the others, so they never mix.
  std::string e2;
  bool back = old_id ? write_link_id(dir, *old_id, &e2) : ::unlink((dir + "/link_id").c_str()) == 0;
  if (width) back = (old_width ? write_width(dir, *old_width, &e2) : ::unlink((dir + "/width").c_str()) == 0) && back;
  if (err) *err += back ? "; nothing changed" : "; the link id may be the new one";
  return false;
}

uint16_t draw_link_id() {
  std::random_device rd;  // the kernel's generator, as draw_epoch
  uint16_t v = 0;
  while (v == 0) v = uint16_t(rd());
  return v;
}

}  // namespace now
