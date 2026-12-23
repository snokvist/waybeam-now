// SPDX-License-Identifier: GPL-2.0-or-later
// Camera settings over the link (ARCHITECTURE D51): the two abstract datagram
// sockets between a camera's now_link and its helper, wbn_set. Plain C.
#pragma once
// To the helper: a new SET's request number (one byte, never 0), then its text.
#define NOW_SET_SOCKET "@now-set"
// To now_link: the text its SETTINGS carry (WIRE §4), 1 to 240 bytes.
#define NOW_SETTINGS_SOCKET "@now-settings"
