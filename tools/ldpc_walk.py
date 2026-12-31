#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""BCC against LDPC over a walk: now_bench --ldpc alt --mcs A,B,.. to a --mute ground.

usage: tools/ldpc_walk.py GROUND.ndjson [MORE.ndjson ...] A,B,..   (the sender's --mcs list)

Every frame airs once, and its counter says its coding (counter % 2) and rate
(A,B,..[(counter / 2) % n]), so the ground's log alone gives what was sent and what arrived.
Several files (turns, or a sender started anew) are put together. Seconds are grouped by RSSI (the mean of what was heard, so it reads high when little is) and
each cell is the share that arrived, BCC / LDPC. A counter gap belongs to the second it ends in.
Last: per rate, the RSSI where half and 90 % arrive for each coding, and the difference in dB.
"""
import json
import sys


def sent(lo, hi, n, i, c):
    """How many counters in (lo, hi] are rate i, coding c."""
    r = 2 * i + c
    return (hi - r) // (2 * n) - (lo - r) // (2 * n)


def cross(pts, want):
    """The RSSI where the share crosses `want`, between the weakest bin over it and the next below."""
    pts = sorted(pts, reverse=True)
    for (r1, p1), (r0, p0) in zip(pts, pts[1:]):
        if p1 >= want > p0:
            return r0 + (r1 - r0) * (want - p0) / (p1 - p0)
    return None


def lines(paths):
    for p in paths:
        yield None
        with open(p, errors="replace") as f:
            yield from f


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    rates = [int(x) for x in sys.argv[-1].split(",")]
    n, last, bins = len(rates), None, {}
    for line in lines(sys.argv[1:-1]):
        if line is None:  # the next file: its counter starts again
            last = None
            continue
        if not line.startswith("{"):
            continue
        try:
            d = json.loads(line)
        except json.JSONDecodeError:
            continue
        if d.get("ev") != "sec" or not d["walk"]["ctr"][1]:
            continue
        lo, hi = d["walk"]["ctr"]
        if last is not None and hi < last:  # the sender was started anew
            last = None
        if last is not None and hi > last:
            b = bins.setdefault(round(d["rx"]["rssi"] / 2) * 2, {})
            for i, m in enumerate(rates):
                for c, name in enumerate(("bcc", "ldpc")):
                    x = b.setdefault((m, c), [0, 0])
                    x[0] += sent(last, hi, n, i, c)
                    x[1] += d["walk"][name][m]
        last = hi
    print("rssi    sent  " + "".join(f"  MCS{m} BCC/LDPC" for m in rates))
    for r in sorted(bins, reverse=True):
        b = bins[r]
        row = "".join(f"  {100 * b[m, 0][1] / max(b[m, 0][0], 1):>5.1f} / {100 * b[m, 1][1] / max(b[m, 1][0], 1):>5.1f}" for m in rates)
        print(f"{r:>4} {sum(x[0] for x in b.values()):>7}  {row}")
    for m in rates:
        out = []
        for want in (0.9, 0.5):
            x = [cross([(r, b[m, c][1] / b[m, c][0]) for r, b in bins.items() if b[m, c][0] >= 20], want) for c in (0, 1)]
            out.append(f"{100 * want:.0f} %: " + (f"BCC {x[0]:.1f}, LDPC {x[1]:.1f}, gain {x[0] - x[1]:+.1f} dB" if None not in x else "not crossed"))
        print(f"MCS{m}  " + "   ".join(out))


if __name__ == "__main__":
    main()
