#!/usr/bin/env python3
"""crsf_sim — the ground's RC stream as now-studio sends it (bench aid).

CRSF RC_CHANNELS_PACKED at --hz (default 100), sticks sweeping, and a
LINK_STATISTICS frame after the RC frame in every 20th datagram (downlink
RSSI and LQ only, int8 dBm: coordination protocols/crsf-rc.md, "waybeam-now:
ground link stats in the RC stream"). Point it at the camera's wbn_rc
(host:14550) to see the camera control modes' OSD before a ground is there.

Runs on the dev host, not on the camera.

Usage:
  crsf_sim.py <host> [port] [--hz 100] [--seconds N] [--no-stats] [--selftest]
"""
# SPDX-License-Identifier: GPL-2.0-or-later
# CRC8 and the LINK_STATISTICS layout as Waybeam-backpack-android tools/crsf.py.
import argparse
import math
import socket
import struct
import sys
import time

ADDR_FC = 0xC8
TYPE_RC = 0x16
TYPE_LINK_STATS = 0x14


def crc8(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = ((crc << 1) ^ 0xD5) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc


def frame(type_byte: int, payload: bytes) -> bytes:
    body = bytes([type_byte]) + payload
    return bytes([ADDR_FC, len(body) + 1]) + body + bytes([crc8(body)])


def pack_channels(ch) -> bytes:
    bits = 0
    for i, v in enumerate(ch):
        bits |= (v & 0x7FF) << (11 * i)
    return bits.to_bytes(22, "little")


def link_stats(dn_rssi_dbm: int, dn_lq: int) -> bytes:
    pl = bytearray(10)
    pl[7] = struct.pack("<b", dn_rssi_dbm)[0]
    pl[8] = max(0, min(100, dn_lq))
    return frame(TYPE_LINK_STATS, bytes(pl))


def sticks(t: float):
    """AETR sweeping slowly, channel 5 toggling every 2 s, the rest centred."""
    s = lambda p: int(992 + 819 * math.sin(2 * math.pi * t / p))
    ch = [992] * 16
    ch[0], ch[1], ch[2], ch[3] = s(4.0), s(5.0), int(172 + 1639 * (0.5 + 0.5 * math.sin(t / 3))), s(6.0)
    ch[4] = 1811 if int(t / 2) % 2 else 172
    return ch


def selftest() -> int:
    if crc8(b"123456789") != 0xBC:
        print("FAIL crc8")
        return 1
    f = frame(TYPE_RC, pack_channels([992] * 16))
    if len(f) != 26 or f[1] != 24:
        print("FAIL rc frame size")
        return 1
    ls = link_stats(-45, 98)
    if len(ls) != 14 or ls[1] != 12 or ls[3 + 7] != 0xD3 or ls[3 + 8] != 98:
        print("FAIL link stats layout")
        return 1
    print("ok   selftest passed")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("host", nargs="?")
    ap.add_argument("port", nargs="?", type=int, default=14550)
    ap.add_argument("--hz", type=float, default=100.0)
    ap.add_argument("--seconds", type=float, default=0.0, help="0 = forever")
    ap.add_argument("--no-stats", action="store_true", help="RC frames only")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()
    if a.selftest:
        return selftest()
    if not a.host:
        ap.error("host is required unless --selftest")
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    period, t0, n = 1.0 / a.hz, time.monotonic(), 0
    print(f"crsf_sim -> {a.host}:{a.port} {a.hz:g} Hz", flush=True)
    try:
        while not a.seconds or time.monotonic() - t0 < a.seconds:
            t = time.monotonic() - t0
            d = frame(TYPE_RC, pack_channels(sticks(t)))
            if not a.no_stats and n % 20 == 0:  # after the RC frame: the tunnel classes by the first byte
                d += link_stats(-40 - int(10 * (0.5 + 0.5 * math.sin(t / 5))), 100 - int(t) % 5)
            sock.sendto(d, (a.host, a.port))
            n += 1
            time.sleep(max(0.0, t0 + n * period - time.monotonic()))
    except KeyboardInterrupt:
        pass
    print(f"sent {n} datagrams", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
