// SPDX-License-Identifier: GPL-2.0-or-later
// The text SET and SETTINGS carry (WIRE §4, ARCHITECTURE D51): `name=value`
// pairs, one space between two. The link checks the form and knows no name:
// what they mean is between the camera's helper (wbn_set) and the ground app.
// Pure.
#pragma once
#include <cstddef>
#include <string>
#include <string_view>

namespace now {

// "a=1 b=-2": names [a-z0-9_]+, values [A-Za-z0-9_.-]+, no name twice.
inline bool settings_text_ok(std::string_view s) {
  const auto name_ok = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; };
  std::string names = " ";
  for (;;) {
    size_t k = 0;
    while (k < s.size() && name_ok(s[k])) k++;
    if (!k || k == s.size() || s[k] != '=') return false;
    const std::string n = " " + std::string(s.substr(0, k)) + " ";
    if (names.find(n) != std::string::npos) return false;
    names += n.substr(1);
    const size_t v = ++k;
    while (k < s.size() && (name_ok(s[k]) || (s[k] >= 'A' && s[k] <= 'Z') || s[k] == '.' || s[k] == '-')) k++;
    if (k == v) return false;
    if (k == s.size()) return true;
    if (s[k] != ' ') return false;
    s.remove_prefix(k + 1);
  }
}
inline bool setting_ok(std::string_view s) { return s.find(' ') == s.npos && settings_text_ok(s); }  // exactly one

// {"a":"1","b":"-2"} of a text settings_text_ok() took.
inline std::string settings_json(std::string_view s) {
  std::string j = "{\"";
  for (const char c : s) {
    if (c == '=') j += "\":\"";
    else if (c == ' ') j += "\",\"";
    else j += c;
  }
  return j + "\"}";
}

}  // namespace now
