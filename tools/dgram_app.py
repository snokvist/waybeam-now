#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""A stand-in application for now_link's sockets (ARCHITECTURE §7).

  dgram_app.py send PATH --pps N --len L --duration S [--burst B]
  dgram_app.py recv PATH --duration S
  dgram_app.py stmt PATH --duration S

`send` writes one datagram per frame: CLOCK_MONOTONIC ns (8 B), a sequence
number (4 B), filler. With --burst B, B datagrams go back to back every
B/pps seconds, the shape of an encoder emitting a frame's slices at once. `recv` binds PATH and prints one JSON summary line:
datagrams, unique, out of order, and send-to-delivery latency. Latency is
only meaningful with both ends on one host. `stmt` binds PATH and prints each
capacity statement (WIRE §9) as one JSON line, with its arrival time.
"""
import argparse, json, os, socket, struct, time

ap = argparse.ArgumentParser()
ap.add_argument("mode", choices=["send", "recv", "stmt"])
ap.add_argument("path")
ap.add_argument("--pps", type=float, default=500)
ap.add_argument("--len", type=int, default=1400)
ap.add_argument("--duration", type=float, default=10)
ap.add_argument("--burst", type=int, default=1)
a = ap.parse_args()
# "@name": a Linux abstract name, as now_link and waybeam_venc's unix:// use.
# "udp://A.B.C.D:PORT": recv only, as now_link --video-out udp:// sends.
udp = a.path.startswith("udp://")
if udp:
    host, port = a.path[6:].rsplit(":", 1)
    addr = (host, int(port))
else:
    addr = "\0" + a.path[1:] if a.path.startswith("@") else a.path


def unlink(path):
    if not path.startswith("@") and not udp:
        os.unlink(path)


if a.mode == "send":
    s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    gap, n, fails = a.burst / a.pps, 0, 0
    t0 = time.monotonic()
    nxt = t0
    while time.monotonic() - t0 < a.duration:
        for _ in range(a.burst):
            p = struct.pack("<QI", time.monotonic_ns(), n) + bytes(max(0, a.len - 12))
            try:
                s.sendto(p, addr)
            except OSError:
                fails += 1
            n += 1
        nxt += gap
        d = nxt - time.monotonic()
        if d > 0:
            time.sleep(d)
    print(json.dumps({"ev": "send", "sent": n, "fails": fails}))
elif a.mode == "stmt":
    try:
        unlink(a.path)
    except FileNotFoundError:
        pass
    s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    s.bind(addr)
    s.settimeout(0.2)
    t0 = time.monotonic()
    while time.monotonic() - t0 < a.duration:
        try:
            p = s.recv(64)
        except socket.timeout:
            continue
        if (len(p), p[:3]) not in ((16, b"\x57\x4e\x01"), (17, b"\x57\x4e\x02")):
            print(json.dumps({"ev": "bad_statement", "len": len(p)}))
            continue
        cap, q, exp = struct.unpack_from("<III", p, 4)
        print(json.dumps({"ev": "stmt", "t": round(time.monotonic() - t0, 3), "link": p[3],
                          "capacity_kbps": cap, "queue_ms": q, "expired": exp,
                          "mode": p[16] if len(p) == 17 else None}), flush=True)
    unlink(a.path)
else:
    try:
        unlink(a.path)
    except FileNotFoundError:
        pass
    s = socket.socket(socket.AF_INET if udp else socket.AF_UNIX, socket.SOCK_DGRAM)
    s.bind(addr)
    s.settimeout(0.2)
    seen, lat, n, ooo, last = set(), [], 0, 0, -1
    t0 = time.monotonic()
    while time.monotonic() - t0 < a.duration:
        try:
            p = s.recv(65536)
        except socket.timeout:
            continue
        now = time.monotonic_ns()
        if len(p) < 12:
            continue
        t, q = struct.unpack_from("<QI", p)
        n += 1
        ooo += q < last
        last = max(last, q)
        seen.add(q)
        lat.append((now - t) / 1e6)
    lat.sort()
    pc = lambda f: round(lat[min(len(lat) - 1, int(f * len(lat)))], 2) if lat else None
    print(json.dumps({"ev": "recv", "datagrams": n, "unique": len(seen), "out_of_order": ooo,
                      "lat_ms_p50": pc(0.5), "lat_ms_p99": pc(0.99), "lat_ms_max": lat[-1] if lat else None}))
    unlink(a.path)
