#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""BCC against LDPC over a walk: now_bench --ldpc alt --mcs A,B,.. to a --mute ground.

usage: tools/ldpc_walk.py GROUND.ndjson [MORE.ndjson ...] A,B,..   (the sender's --mcs list)

Every frame airs once, and its counter says its coding (counter % 2) and rate
(A,B,..[(counter / 2) % n]), so the ground's log alone gives what was sent and what arrived.
Several files (turns) are put together. Seconds are grouped by RSSI, and each cell is the share
that arrived, BCC / LDPC. The RSSI is the mean of what was heard, so it reads high when little is.

A second in which nothing was heard has no RSSI: its frames are left out for both codings, as are
those lost up to the first frame heard after it, and the count of such seconds is printed.

Last: per rate, the RSSI where 90 % and half arrive for each coding, sought from the weak end, and
the difference, with the middle 90 % of 300 redraws of the walk in blocks of 5 seconds. A range
that includes 0 shows no gain. On made-up walks with a 3 dB gain the answers were 2.2 to 3.7.
"""
import json
import random
import sys

WANT = (0.9, 0.5)


def sent(lo, hi, n, i, c):
    """How many counters in (lo, hi] are rate i, coding c."""
    r = 2 * i + c
    return (hi - r) // (2 * n) - (lo - r) // (2 * n)


def cross(pts, want):
    """The RSSI where the share crosses `want`: the first crossing seen from the weak end."""
    pts = sorted(pts)
    for (r0, p0), (r1, p1) in zip(pts, pts[1:]):
        if p0 < want <= p1:
            return r0 + (r1 - r0) * (want - p0) / (p1 - p0)
    return None


def read(path, rates):
    """[(rssi, {(rate, coding): (sent, arrived)})] by second, and how many between them were silent."""
    n, last, out, silent, pending = len(rates), None, [], 0, 0
    for line in open(path, errors="replace"):
        if not line.startswith("{"):
            continue
        try:
            d = json.loads(line)
        except json.JSONDecodeError:
            continue
        if d.get("ev") != "sec":
            continue
        w = d["walk"]
        lo, hi = w["ctr"]
        if not hi:
            last = None
            pending += bool(out)  # before the first frame and after the last one nobody was sending
            continue
        silent, pending = silent + pending, 0
        extra = [m for m in range(8) if m not in rates and w["bcc"][m] + w["ldpc"][m]]
        if extra:
            sys.exit(f"{path}: frames at MCS{extra} arrived, which the list {rates} does not have")
        fresh = last is None or hi < last or w.get("anew", False)  # no "anew" in logs before 2026-12-31 13:00
        cell = {}
        for i, m in enumerate(rates):
            for c, name in enumerate(("bcc", "ldpc")):
                # From a fresh start the first frame heard only marks where to count from.
                first = fresh and (lo // 2) % n == i and lo % 2 == c
                cell[m, c] = (sent(lo if fresh else last, hi, n, i, c), w[name][m] - first)
        out.append((d["rx"]["rssi"], cell))
        last = hi
    return out, silent


def table(secs):
    bins = {}
    for rssi, cell in secs:
        b = bins.setdefault(round(rssi / 2) * 2, {})
        for k, (s, a) in cell.items():
            x = b.setdefault(k, [0, 0])
            x[0] += s
            x[1] += a
    return bins


def crossings(bins, m, want):
    return [cross([(r, b[m, c][1] / b[m, c][0]) for r, b in bins.items() if b[m, c][0] >= 20], want) for c in (0, 1)]


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    rates = [int(x) for x in sys.argv[-1].split(",")]
    if len(set(rates)) != len(rates) or not all(0 <= m <= 7 for m in rates):
        sys.exit(f"{rates}: each rate once, 0 to 7")
    secs, silent = [], 0
    for path in sys.argv[1:-1]:
        s, q = read(path, rates)
        secs += s
        silent += q
    bins = table(secs)
    for m in rates:
        for c in (0, 1):
            s, a = (sum(b[m, c][k] for b in bins.values()) for k in (0, 1))
            if a > s:
                sys.exit(f"MCS{m}: {a} arrived of {s} sent. Is {rates} the sender's list, in its order?")
    print(f"{len(secs)} seconds with frames, {silent} silent between them (left out)")
    print("rssi    sent  " + "".join(f"  MCS{m} BCC/LDPC" for m in rates))
    for r in sorted(bins, reverse=True):
        b = bins[r]
        row = "".join("  " + " / ".join(f"{100 * b[m, c][1] / b[m, c][0]:>5.1f}" if b[m, c][0] else "    -" for c in (0, 1)) for m in rates)
        print(f"{r:>4} {sum(x[0] for x in b.values()):>7}  {row}")
    rnd = random.Random(1)
    blocks = [secs[i:i + 5] for i in range(0, len(secs), 5)]
    redraws = [table([s for _ in blocks for s in rnd.choice(blocks)]) for _ in range(300)]
    for m in rates:
        out = []
        for want in WANT:
            x = crossings(bins, m, want)
            if None in x:
                out.append(f"{100 * want:.0f} %: not crossed by {'both' if x[0] == x[1] else 'BCC' if x[0] is None else 'LDPC'}")
                continue
            g = sorted(y[0] - y[1] for y in (crossings(t, m, want) for t in redraws) if None not in y)
            span = f"{g[len(g) // 20]:+.1f} to {g[-1 - len(g) // 20]:+.1f}" if len(g) >= 200 else "range unknown, too few crossings"
            out.append(f"{100 * want:.0f} %: BCC {x[0]:.1f}, LDPC {x[1]:.1f}, gain {x[0] - x[1]:+.1f} dB ({span})")
        print(f"MCS{m}  " + "   ".join(out))


if __name__ == "__main__":
    main()
