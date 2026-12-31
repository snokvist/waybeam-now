// SPDX-License-Identifier: GPL-2.0-only
// The state directory (D30, D31, D39): `link_id` (4 hex digits), `channel`
// (decimal), a ground's `width` (10 or 20, its channel's in MHz) and a
// camera's `cap` (its throughput mode's cap in kbit/s, decimal; the mode has
// the width), one value per file, each written atomically (temporary file,
// fsync, rename, fsync of the directory). now_link reads them at start;
// --link-id, --channel and --width are only the defaults while a file is absent.
// A camera without a `link_id` draws one and keeps it here; a ground's
// files are written by a pick from the scan. `cap` is written when the
// ground's MODE command changes the mode.
#pragma once
#include <cstdint>
#include <optional>
#include <string>

#include "now/statement.h"

namespace now {

inline constexpr char kStateDir[] = NOW_STATE_DIR;

// Every 5 GHz 20 MHz channel, DFS included (D31): the scan's order.
inline constexpr uint8_t kChannels[] = {36,  40,  44,  48,  52,  56,  60,  64,  100, 104, 108, 112, 116,
                                        120, 124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165};
inline constexpr size_t kNumChannels = sizeof kChannels;
bool valid_channel(unsigned ch);

// "5742\n" -> 0x5742; nullopt for anything else (not 4 hex digits, or 0).
std::optional<uint16_t> parse_link_id(const std::string& text);
// "100\n" -> 100; nullopt unless one of kChannels.
std::optional<uint8_t> parse_channel(const std::string& text);

// The file's value; nullopt when it is absent or unreadable, and also when
// its content is invalid (then `bad` is set, for a warning).
std::optional<uint16_t> read_link_id(const std::string& dir, bool* bad);
std::optional<uint8_t> read_channel(const std::string& dir, bool* bad);
// "10\n" -> true, "20\n" -> false: narrow or not.
std::optional<bool> parse_width(const std::string& text);
std::optional<bool> read_width(const std::string& dir, bool* bad);
// "12000\n" -> 1: the mode (link.h kModes) with that cap; "auto" and
// "auto60" -> the two auto modes (D46), which the file stores, never a rung.
std::optional<uint8_t> parse_cap(const std::string& text);
// A mode as `cap` and /mode name it: its cap, "auto" or "auto60".
std::string mode_text(uint8_t mode);
// The same as a JSON value: a number, or an auto's name quoted.
std::string mode_json(uint8_t mode);
std::optional<uint8_t> read_mode(const std::string& dir, bool* bad);

// Each creates the directory (and its parents) if needed; false + err on
// failure. A pick writes the id first, then the width, the channel last, and on
// a failed write puts the others back (or none), so they never mix.
bool write_link_id(const std::string& dir, uint16_t id, std::string* err);
bool write_pick(const std::string& dir, uint8_t ch, uint16_t id, bool narrow, std::string* err);
bool write_width(const std::string& dir, bool narrow, std::string* err);  // a ground's kept change of width
bool write_channel(const std::string& dir, uint8_t ch, std::string* err);  // a committed jump (D32)
bool write_mode(const std::string& dir, uint8_t mode, std::string* err);   // a camera's mode change (D39)

uint16_t draw_link_id();  // random, never 0 (D30)

}  // namespace now
