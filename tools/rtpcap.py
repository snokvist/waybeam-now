#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Reduce a pcap of now_link's --video-out: RTP H.265 (PT 97) over UDP on lo.

usage: tools/rtpcap.py PCAP [EVENTS.ndjson] [--win-before S] [--win-after S]

Capture with `tcpdump -i lo -s 64 -w PCAP udp port 5600`: the headers and the
first payload bytes are enough. Reports sequence gaps, frames (one RTP
timestamp each), damaged frames, keyframes (an IRAP NAL: IDR or CRA),
param_sets (non-IRAP access units carrying a VPS: venc resends the parameter
sets every GOP in intra-refresh mode, on an ordinary P frame), frame-interval outliers
and payload sizes.

A frame is damaged when a gap touches it: a gap after a packet with the
marker bit lost the next frame's leading packets, any other gap the current
frame's tail. The last frame of the capture is left out (the capture cuts it).

EVENTS is BENCH B2's swap log ({"ev":"swap","post_wall":T}) or B3's run log
({"ev":"mute","wall":T}): the counts are then split into each event's window
(--win-before, default 0.5 s, to --win-after, default 2 s) and the rest.
"""
import json
import statistics
import struct
import sys

args = sys.argv[1:]
wb, wa = 0.5, 2.0
for flag in ("--win-before", "--win-after"):
    if flag in args:
        i = args.index(flag)
        if flag == "--win-before":
            wb = float(args[i + 1])
        else:
            wa = float(args[i + 1])
        del args[i:i + 2]
if not args:
    sys.exit(__doc__)
events = []
if len(args) > 1:
    for line in open(args[1]):
        d = json.loads(line)
        if d.get("ev") == "swap":
            events.append((d["post_wall"], d.get("kbps")))
        elif d.get("ev") == "mute":
            events.append((d["wall"], "mute"))

raw = open(args[0], "rb").read()
magic = struct.unpack("<I", raw[:4])[0]
end = "<" if magic in (0xa1b2c3d4, 0xa1b23c4d) else ">"
nano = magic in (0xa1b23c4d, 0x4d3cb2a1)
l2 = {1: 14, 113: 16, 276: 20, 0: 4}[struct.unpack(end + "I", raw[20:24])[0]]
vid = []  # (time, seq, ts, marker, nal, nal_start, payload bytes)
off = 24
while off + 16 <= len(raw):
    sec, frac, incl, orig = struct.unpack(end + "IIII", raw[off:off + 16])
    data = raw[off + 16:off + 16 + incl]
    off += 16 + incl
    ip = data[l2:]
    if len(ip) < 28:
        continue  # a record cut short
    ihl = (ip[0] & 15) * 4
    rtp = ip[ihl + 8:]
    if len(rtp) < 14 or rtp[1] & 0x7f != 97:
        continue  # not video: PT 98 is another stream
    seq, ts = struct.unpack(">HI", rtp[2:8])
    pl = rtp[12 + 4 * (rtp[0] & 15):]
    nal = (pl[0] >> 1) & 0x3f if pl else -1
    start = True
    if nal == 49 and len(pl) >= 3:  # a fragmentation unit
        start, nal = bool(pl[2] & 0x80), pl[2] & 0x3f
    vid.append((sec + frac / (1e9 if nano else 1e6), seq, ts, rtp[1] >> 7, nal, start, orig - l2 - ihl - 8))
if not vid:
    sys.exit("no PT 97 packets")

order, frames = [], {}
for p in vid:
    if p[2] not in frames:
        frames[p[2]] = []
        order.append(p[2])
    frames[p[2]].append(p)
gaps, damaged = [], set()
for a, b in zip(vid, vid[1:]):
    d = (b[1] - a[1]) & 0xffff
    if d != 1:
        gaps.append((b[0], d - 1 if d < 0x8000 else -1))  # -1: reordered
        damaged.add(b[2] if a[3] else a[2])
damaged.discard(order[-1])
broken = [frames[ts][0][0] for ts in order if ts in damaged]
key = [frames[ts][0][0] for ts in order if any(p[4] in (19, 20, 21) and p[5] for p in frames[ts])]
psets = sum(1 for ts in order if any(p[4] == 32 for p in frames[ts])) - len(key)  # every IRAP AU has a VPS too
steps = [(b - a) & 0xffffffff for a, b in zip(order, order[1:])]
med = statistics.median(steps)
outl = [frames[b][0][0] for b, s in zip(order[1:], steps) if s > 1.5 * med]
sizes = sorted(p[6] for p in vid)
print("video packets", len(vid), "span_s", round(vid[-1][0] - vid[0][0], 1))
print("frames", len(order), "fps", round(90000 / med, 1))
print("seq_gaps", len(gaps), "missing_pkts", sum(m for _, m in gaps if m > 0), "reorders", sum(1 for _, m in gaps if m < 0))
print("damaged_frames", len(broken), "keyframes", len(key), "param_sets", psets, "ts_step_outliers", len(outl))
print("payload p50", sizes[len(sizes) // 2], "p90", sizes[9 * len(sizes) // 10], "max", sizes[-1])

if events:
    def inwin(t):
        return any(w - wb <= t <= w + wa for w, _ in events)
    win_s = len(events) * (wb + wa)
    out_s = vid[-1][0] - vid[0][0] - win_s
    for name, ev in (("damaged", broken), ("keyframes", key), ("gaps", [g[0] for g in gaps]), ("ts_outliers", outl)):
        w = sum(1 for t in ev if inwin(t))
        print(f"{name:12} in_windows {w:5} ({w / win_s:.2f}/s)   outside {len(ev) - w:5} ({(len(ev) - w) / out_s:.2f}/s)")
    print("per event: what, keyframes, damaged, gaps, ts_outliers in its window; first keyframe after it (ms)")
    for w, what in events:
        def c(ev):
            return sum(1 for t in ev if w - wb <= t <= w + wa)
        first = next((round((t - w) * 1e3) for t in key if t >= w), None)
        print(what, c(key), c(broken), c([g[0] for g in gaps]), c(outl), first)
