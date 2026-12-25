#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""mspdp_sim — fabricate an MSP DisplayPort stream over UDP (bench aid).

From waybeam-hub 69f98d6 tools/mspdp_sim.py (relicensed GPL-2.0-or-later by
its author), for wbn_osd: --grid added, the telemetry value frames removed
(wbn_osd draws the DisplayPort grid only).

A bench camera may have no FC on its UART, and Betaflight will not push
DisplayPort over its USB VCP. This generates the stream: MSPv1 frames
byte-identical to what a Betaflight UART would carry, sent as UDP datagrams
to wbn_osd's --msp-udp port.

Runs on the dev host, deliberately NOT on the craft — the craft is what is
being measured, and a generator process there would pollute the CPU numbers.

Usage:
  mspdp_sim.py <host> <port> [--hz 12] [--mode realistic|static|churn]
               [--grid 53x20] [--seconds N] [--selftest]

Modes select the OSD load, which is the point of the exercise:
  realistic  a ~12-element Betaflight screen with ticking values
  static     the same screen, values frozen — generation still advances, so
             this isolates the invalidate/flush path from the glyph blit
  churn      every cell of the grid rewritten each frame (worst case)
"""
# SPDX-License-Identifier: GPL-2.0-only
import argparse
import math
import socket
import sys
import time

MSP_DISPLAYPORT, MSP_SET_OSD_CANVAS = 182, 188

DP_HEARTBEAT, DP_CLEAR_SCREEN, DP_WRITE_STRING, DP_DRAW_SCREEN = 0, 2, 3, 4

COLS, ROWS = 53, 20  # --grid


def msp_frame(cmd, payload=b"", direction=b">"):
    """MSPv1: $M<dir><size><cmd><payload><xor of size,cmd,payload>."""
    size = len(payload)
    body = bytes([size, cmd]) + payload
    checksum = 0
    for b in body:
        checksum ^= b
    return b"$M" + direction + body + bytes([checksum])


def write_string(row, col, text, attr=0):
    text = text[: COLS - col]
    return msp_frame(
        MSP_DISPLAYPORT,
        bytes([DP_WRITE_STRING, row, col, attr]) + text.encode("latin-1"),
    )


def realistic_screen(t, frozen=False):
    """A ~12-element Betaflight HD layout. Values tick unless frozen."""
    if frozen:
        t = 0.0
    volt = 16.0 + math.sin(t * 0.3) * 0.8
    amps = 12.0 + math.sin(t) * 4.0
    mah = int(t * 12) % 2000
    alt = 30 + math.sin(t * 0.5) * 25
    spd = 45 + math.sin(t * 0.6) * 20
    hdg = int((t * 20) % 360)
    rssi = int(85 + math.sin(t * 0.9) * 12)
    mins, secs = divmod(int(t), 60)

    out = [
        (1, 2, f"{volt:5.2f}V"),
        (1, 12, f"{amps:5.1f}A"),
        (1, 22, f"{mah:5d}mAh"),
        (1, 40, f"RSSI {rssi:3d}"),
        (2, 2, f"ALT {alt:6.1f}m"),
        (2, 22, f"SPD {spd:5.1f}"),
        (2, 40, f"HDG {hdg:3d}"),
        (10, 24, ">"),
        (17, 2, f"SATS 14  {mins:02d}:{secs:02d}"),
        (18, 2, "ANGLE"),
        (18, 40, "ARMED" if int(t) % 8 < 6 else "DISARM"),
        (19, 18, "BATTERY LOW" if volt < 15.5 else ""),
    ]
    # A blinking element exercises the blink path, which repaints on its own
    # timer independently of the canvas generation.
    return [(r, c, s, 0x40 if "LOW" in s else 0) for r, c, s in out
            if s and r < ROWS and c < COLS]


def churn_screen(t):
    """Every cell rewritten — the worst case for the dirty-area union."""
    base = int(t * 7)
    return [
        (r, 0, "".join(chr(0x21 + ((base + r * COLS + c) % 90))
                       for c in range(COLS)), 0)
        for r in range(ROWS)
    ]


def selftest():
    """The spec gives a byte-exact SET_OSD_CANVAS frame; if the checksum
    implementation is wrong, everything downstream is silently garbage."""
    expect = bytes.fromhex("244d3c02bc35149f")
    got = msp_frame(MSP_SET_OSD_CANVAS, bytes([COLS, ROWS]), direction=b"<")
    if got != expect:
        print(f"FAIL checksum: got {got.hex()} want {expect.hex()}")
        return 1
    print(f"ok   SET_OSD_CANVAS {got.hex()}")

    # $M> size=6 cmd=182 sub=3 row=3 col=5 attr=0 "AB" xor=0xb6
    f = write_string(3, 5, "AB")
    want = bytes.fromhex("244d3e06b6030305004142b6")
    if f != want:
        print(f"FAIL write_string: got {f.hex()} want {want.hex()}")
        return 1
    print(f"ok   WRITE_STRING {f.hex()}")

    # Right-edge clamp: the parser clamps too, but a sender that overruns
    # would be relying on that rather than framing correctly.
    long_f = write_string(0, COLS - 3, "ABCDEF")
    if long_f[3] != 4 + 3:   # sub/row/col/attr + the 3 chars that fit
        print(f"FAIL right-edge clamp: size {long_f[3]}")
        return 1
    print("ok   right-edge clamp")
    print("ok   selftest passed")
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("host", nargs="?")
    ap.add_argument("port", nargs="?", type=int)
    ap.add_argument("--hz", type=float, default=12.0,
                    help="DRAW_SCREEN cycles per second (BF measures ~12)")
    ap.add_argument("--mode", default="realistic",
                    choices=["realistic", "static", "churn"])
    ap.add_argument("--seconds", type=float, default=0.0, help="0 = forever")
    ap.add_argument("--grid", default="53x20", help="the FC canvas, CxR")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    global COLS, ROWS
    COLS, ROWS = (int(v) for v in args.grid.split("x"))

    if args.selftest:
        return selftest()
    if not args.host or not args.port:
        ap.error("host and port are required unless --selftest")

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    dest = (args.host, args.port)
    period = 1.0 / args.hz
    t0 = time.monotonic()
    cycles = 0
    datagrams = 0
    next_tick = t0

    print(f"mspdp_sim -> {args.host}:{args.port} mode={args.mode} "
          f"{args.hz:g} Hz", flush=True)
    try:
        while True:
            now = time.monotonic()
            t = now - t0
            if args.seconds and t >= args.seconds:
                break

            if args.mode == "churn":
                cells = churn_screen(t)
            else:
                cells = realistic_screen(t, frozen=(args.mode == "static"))

            # One cycle = HEARTBEAT, CLEAR, N writes, DRAW. The CLEAR+full
            # redraw each cycle is what makes a lost datagram self-healing.
            frames = [msp_frame(MSP_DISPLAYPORT, bytes([DP_HEARTBEAT])),
                      msp_frame(MSP_DISPLAYPORT, bytes([DP_CLEAR_SCREEN]))]
            frames += [write_string(r, c, s, a) for r, c, s, a in cells]
            frames.append(msp_frame(MSP_DISPLAYPORT, bytes([DP_DRAW_SCREEN])))

            # Pack whole frames into datagrams, never splitting one across a
            # boundary: a dropped datagram then costs whole frames, which the
            # next cycle repaints, rather than desyncing the parser.
            buf = b""
            for fr in frames:
                if len(buf) + len(fr) > 1400:
                    sock.sendto(buf, dest)
                    datagrams += 1
                    buf = b""
                buf += fr
            if buf:
                sock.sendto(buf, dest)
                datagrams += 1

            cycles += 1
            if cycles % (int(args.hz) * 10 or 1) == 0:
                print(f"  {t:6.1f}s  {cycles} cycles, {datagrams} datagrams",
                      flush=True)

            next_tick += period
            sleep = next_tick - time.monotonic()
            if sleep > 0:
                time.sleep(sleep)
            else:
                next_tick = time.monotonic()
    except KeyboardInterrupt:
        pass
    print(f"sent {cycles} cycles / {datagrams} datagrams", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
