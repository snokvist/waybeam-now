// SPDX-License-Identifier: GPL-2.0-only
// The state directory (D30, D31): values, files, and an atomic replace.
// Headless: a temporary directory.
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "check.h"
#include "../src/state.h"

using namespace now;

static void put(const std::string& path, const char* text) {
  FILE* f = std::fopen(path.c_str(), "w");
  std::fputs(text, f);
  std::fclose(f);
}

int main() {
  // The channels: 25, all 5 GHz 20 MHz, DFS included; nothing else.
  CHECK(kNumChannels == 25 && valid_channel(36) && valid_channel(100) && valid_channel(144) && valid_channel(165));
  CHECK(!valid_channel(0) && !valid_channel(37) && !valid_channel(68) && !valid_channel(169) && !valid_channel(6));

  // Values: exactly 4 hex digits (never 0) and a listed channel, one newline allowed.
  CHECK(parse_link_id("5742\n") == uint16_t(0x5742) && parse_link_id("a0Ff") == uint16_t(0xA0FF));
  CHECK(!parse_link_id("") && !parse_link_id("0000\n") && !parse_link_id("574") && !parse_link_id("57421") &&
        !parse_link_id("57g2") && !parse_link_id("5742\n\n") && !parse_link_id(" 5742"));
  CHECK(parse_channel("100\n") == uint8_t(100) && parse_channel("36") == uint8_t(36));
  CHECK(!parse_channel("37") && !parse_channel("-36") && !parse_channel("1000") && !parse_channel("") &&
        !parse_channel("36 "));

  char tmpl[] = "/tmp/now_state_testXXXXXX";
  const std::string root = mkdtemp(tmpl);
  const std::string dir = root + "/a/b";  // created, parents too

  // Absent: nullopt, not bad.
  bool bad = false;
  CHECK(!read_link_id(dir, &bad) && !read_channel(dir, &bad) && !bad);

  // Written, read back; a rewrite replaces the value and leaves no temporary file.
  std::string err;
  CHECK(write_pick(dir, 149, 0x0abc, true, &err));
  CHECK(read_width(dir, &bad) == true && !bad);
  CHECK(read_link_id(dir, &bad) == uint16_t(0x0abc) && read_channel(dir, &bad) == uint8_t(149) && !bad);
  CHECK(write_link_id(dir, 0xbeef, &err) && read_link_id(dir, &bad) == uint16_t(0xbeef));
  CHECK(access((dir + "/.link_id.tmp").c_str(), F_OK) != 0 && access((dir + "/.channel.tmp").c_str(), F_OK) != 0);

  // Invalid content: nullopt, and bad set for the warning.
  put(dir + "/channel", "13\n");
  CHECK(!read_channel(dir, &bad) && bad);

  put(dir + "/width", "40\n");
  bad = false;
  CHECK(!read_width(dir, &bad) && bad);
  bad = false;
  CHECK(write_width(dir, false, &err) && read_width(dir, &bad) == false && !bad);
  CHECK(parse_cap("1500\n") == uint8_t(NOW_MODE_10MHZ) && mode_text(NOW_MODE_10MHZ) == "1500");

  // D39: a camera's mode, kept as its cap in kbit/s; anything else is not a mode.
  CHECK(parse_cap("8000\n") == uint8_t(0) && parse_cap("12000") == uint8_t(1));
  CHECK(!parse_cap("16000") && !parse_cap("") && !parse_cap("12000 ") && !parse_cap("1"));
  // D46: auto is stored as the word, never its rung's cap; 0 (its kModes cap) is not a mode.
  CHECK(parse_cap("auto\n") == uint8_t(NOW_MODE_AUTO) && !parse_cap("0") && !parse_cap("18000") && !parse_cap("Auto"));
  CHECK(mode_text(NOW_MODE_AUTO) == "auto" && mode_json(NOW_MODE_AUTO) == "\"auto\"" && mode_json(1) == "12000");
  bad = false;
  CHECK(!read_mode(dir, &bad) && !bad);
  CHECK(write_mode(dir, 1, &err) && read_mode(dir, &bad) == uint8_t(1) && !bad);
  CHECK(write_mode(dir, NOW_MODE_AUTO, &err) && read_mode(dir, &bad) == uint8_t(NOW_MODE_AUTO) && !bad);
  // D46 (2026-12-15): AUTO 60 by name.
  CHECK(parse_cap("auto60\n") == uint8_t(NOW_MODE_AUTO60) && !parse_cap("auto50") && !parse_cap("auto 60"));
  CHECK(!parse_cap("auto100"));  // mode 4's name until 2026-12-15: a stored one is no mode, so AUTO 50 at start
  CHECK(mode_text(NOW_MODE_AUTO60) == "auto60" && mode_json(NOW_MODE_AUTO60) == "\"auto60\"");
  CHECK(write_mode(dir, NOW_MODE_AUTO60, &err) && read_mode(dir, &bad) == uint8_t(NOW_MODE_AUTO60) && !bad);
  CHECK(write_mode(dir, 0, &err) && read_mode(dir, &bad) == uint8_t(0) && !bad);
  put(dir + "/cap", "9000\n");
  CHECK(!read_mode(dir, &bad) && bad);
  bad = false;

  // A pick whose channel cannot be written puts the old id back: never mixed.
  CHECK(write_pick(dir, 36, 0x1111, false, &err) && read_link_id(dir, &bad) == uint16_t(0x1111));
  CHECK(mkdir((dir + "/.channel.tmp").c_str(), 0755) == 0);  // the channel's temporary file cannot be opened
  err.clear();
  CHECK(!write_pick(dir, 100, 0x2222, true, &err) && err.find("nothing changed") != std::string::npos);
  bad = false;
  CHECK(read_link_id(dir, &bad) == uint16_t(0x1111) && read_channel(dir, &bad) == uint8_t(36) && read_width(dir, &bad) == false && !bad);
  rmdir((dir + "/.channel.tmp").c_str());

  // A directory that cannot be made: false with a reason.
  put(root + "/file", "x");
  err.clear();
  CHECK(!write_link_id(root + "/file/sub", 1, &err) && !err.empty());

  // The draw: never 0, and not one value every time.
  bool differs = false;
  const uint16_t first = draw_link_id();
  for (int i = 0; i < 64; i++) {
    const uint16_t v = draw_link_id();
    CHECK(v != 0);
    differs = differs || v != first;
  }
  CHECK(first != 0 && differs);

  const std::string rm = "rm -rf " + root;
  CHECK(std::system(rm.c_str()) == 0);
  return check_done("state");
}
