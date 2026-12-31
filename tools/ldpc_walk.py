#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""BCC against LDPC on a weak signal: now_bench --ldpc alt --mcs A,B,.. to a --mute ground.

usage: tools/ldpc_walk.py GROUND.ndjson [MORE.ndjson ...] A,B,..   (the sender's --mcs list)

The files are one ground card's turns. Another card reads the signal differently: a call of its own.
Every frame airs once, and its counter says its coding (counter % 2) and rate
(A,B,..[(counter / 2) % n]), so the ground's log alone gives what was sent and what arrived.
A second in which nothing was heard is left out for both codings, as are the frames lost up to the
first one heard after it.

1. By turn: the share that arrived, BCC / LDPC, at each rate.
2. By signal (RSSI, the mean of what was heard, so it reads high when little is): the same.
3. The verdict, by rate: how many more of 100 frames arrived in LDPC than in BCC, with a 99 % range
   from redraws of the log in blocks of 5 seconds. It counts only where the rate was at its limit:
   turns and signals (2 dB) at which 5 to 95 % of both codings' frames together arrived. Elsewhere
   both arrive, or neither, and would only thin the difference out. A stall of the ground loses both
   alike and reads as no difference. Two rates must agree before it counts. It answers whether, not how
   many dB.
4. The gain in dB, by rate, where the log allows one: a curve of share against RSSI, one steepness for
   both codings, over the seconds in which the signal held still. Rough: it can be off by a dB and more,
   most where the place was too good (BENCH 2026-12-31). The verdict and the tables go first.
"""
import json
import math
import random
import sys

BLOCK, REDRAWS = 5, 300
LEAST = 1.0  # a verdict wants this many frames of 100 between the codings: chance alone rarely gives it
STEADY = 1.5  # dB from the second before and after: a second for the curve
SPAN = 6  # dB of RSSI the curve's seconds must cover, else its steepness is a guess


def sent(lo, hi, n, i, c):
    """How many counters in (lo, hi] are rate i, coding c."""
    r = 2 * i + c
    return (hi - r) // (2 * n) - (lo - r) // (2 * n)


def read(path, rates):
    """One turn: [rssi, {(rate, coding): (sent, arrived)}, held still] by second, a line about it, its card."""
    n, last, out, silent, tail, card, flags = len(rates), None, [], 0, 0, None, [0, 0]
    for line in open(path, errors="replace"):
        if not line.startswith("{"):
            continue
        try:
            d = json.loads(line)
        except json.JSONDecodeError:
            continue
        if d.get("ev") == "up":
            card = d.get("adapter")
        if d.get("ev") != "sec" or "walk" not in d or d["rx"].get("rssi") is None:
            continue
        w = d["walk"]
        lo, hi = w["ctr"]
        if not hi:
            last = None
            tail += 1
            continue
        silent, tail = silent + (tail if out else 0), 0
        extra = [m for m in range(8) if m not in rates and w["bcc"][m] + w["ldpc"][m]]
        if extra:
            sys.exit(f"{path}: frames at MCS{extra} arrived, which the list {rates} does not have")
        fresh = last is None or hi < last or w.get("anew", False)  # no "anew" in the first logs
        cell = {}
        for i, m in enumerate(rates):
            for c, name in enumerate(("bcc", "ldpc")):
                # From a fresh start the first frame heard only marks where to count from.
                first = fresh and (lo // 2) % n == i and lo % 2 == c
                cell[m, c] = (sent(lo if fresh else last, hi, n, i, c), w[name][m] - first)
        rssi = d["rx"]["rssi"]
        near = out and not fresh and abs(rssi - out[-1][0]) <= STEADY
        if out and not near:
            out[-1][2] = False
        out.append([rssi, cell, bool(near) or not out])
        last = hi
        for c, name in enumerate(("bcc", "ldpc")):  # the chip's own word on what it decoded
            flags[c] += w["flagged"][c] if "flagged" in w else d["coding"][name]["flagged"] if "coding" in d else 0
    got = [sum(cell[m, c][1] for _, cell, _ in out for m in rates) for c in (0, 1)]
    if got[1] >= 50 and (flags[1] < 0.95 * got[1] or flags[0] > 0.05 * got[0]):
        print(f"WARNING {path}: the chip marked {flags[1]} of {got[1]} LDPC and {flags[0]} of {got[0]} BCC frames as LDPC. "
              "Were they sent as the counter says?")
    return out, f"heard in {len(out)} s, silent for {silent} s between and {tail} s at the end", card


def total(secs, m, c):
    return [sum(cell[m, c][k] for _, cell, _ in secs) for k in (0, 1)]


def shares(secs, rates):
    out = []
    for m in rates:
        (s0, a0), (s1, a1) = total(secs, m, 0), total(secs, m, 1)
        out.append(f"{100 * a0 / s0:>5.1f} / {100 * a1 / s1:>5.1f}" if s0 and s1 else "    - /     -")
    return "  " + "  ".join(out)


def level(sec):
    return round(sec[0] / 2) * 2


def at_limit(turns, m):
    """[(turn, level)] at which 5 to 95 % of rate m's frames arrived, both codings together."""
    out = set()
    for t, secs in enumerate(turns):
        for r in {level(x) for x in secs}:
            (s0, a0), (s1, a1) = (total([x for x in secs if level(x) == r], m, c) for c in (0, 1))
            if s0 + s1 and 0.05 * (s0 + s1) <= a0 + a1 <= 0.95 * (s0 + s1):
                out.add((t, r))
    return out


def more(turns, m, where):
    """LDPC's share less BCC's at rate m, of 100, in the seconds of `where`; None: none there."""
    (s0, a0), (s1, a1) = (total([x for t, secs in enumerate(turns) for x in secs if (t, level(x)) in where], m, c) for c in (0, 1))
    return 100 * (a1 / s1 - a0 / s0) if s0 and s1 else None


def fit(secs, m):
    """Logistic curve, share against RSSI, with one steepness and LDPC shifted: the shift in dB, or None."""
    pts = {}
    for rssi, cell, still in secs:
        if not still:
            continue
        for c in (0, 1):
            x = pts.setdefault((round(rssi * 2) / 2, c), [0, 0])
            x[0] += cell[m, c][0]
            x[1] += cell[m, c][1]
    for c in (0, 1):  # a coding that lost, or got through, next to nothing says nothing about where it fails
        s, a = (sum(v[k] for (_, d), v in pts.items() if d == c) for k in (0, 1))
        if a < 20 or s - a < 20:
            return None
    mid = sum(r * v[0] for (r, _), v in pts.items()) / sum(v[0] for v in pts.values())
    if max(r for r, _ in pts) - min(r for r, _ in pts) < SPAN:
        return None
    b = [0.0, 0.5, 0.0]  # level, steepness per dB, LDPC's lead
    for _ in range(40):
        g, h = [0.0] * 3, [[1e-6 * (i == j) for j in range(3)] for i in range(3)]
        for (r, c), (s, a) in pts.items():
            x = (1.0, r - mid, float(c))
            p = 1 / (1 + math.exp(-max(-30.0, min(30.0, sum(u * v for u, v in zip(b, x))))))
            for i in range(3):
                g[i] += (a - s * p) * x[i]
                for j in range(3):
                    h[i][j] += s * p * (1 - p) * x[i] * x[j]
        for i in range(3):  # solve h * step = g
            for j in range(i + 1, 3):
                q = h[j][i] / h[i][i]
                g[j] -= q * g[i]
                for k in range(i, 3):
                    h[j][k] -= q * h[i][k]
        step = [0.0] * 3
        for i in (2, 1, 0):
            step[i] = (g[i] - sum(h[i][k] * step[k] for k in range(i + 1, 3))) / h[i][i]
        big = max(map(abs, step))
        b = [u + v * min(1.0, 2.0 / big if big else 1.0) for u, v in zip(b, step)]
        if big < 1e-6:
            break
    return b[2] / b[1] if b[1] > 0.05 else None  # flatter than that: the RSSI does not explain the losses


def redraw(turns, rnd):
    """Blocks of seconds drawn anew, each turn from its own."""
    out = []
    for secs in turns:
        blocks = [secs[i:i + BLOCK] for i in range(0, len(secs), BLOCK)]
        out.append([s for _ in blocks for s in rnd.choice(blocks)])
    return out


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    rates = [int(x) for x in sys.argv[-1].split(",")]
    if len(set(rates)) != len(rates) or not all(0 <= m <= 7 for m in rates):
        sys.exit(f"{rates}: each rate once, 0 to 7")
    if len(set(sys.argv[1:-1])) != len(sys.argv) - 2:
        sys.exit("a file is given twice")
    turns, cards = [], set()
    head = "BCC / LDPC, %   " + "  ".join(f"{'MCS' + str(m):>13}" for m in rates)
    print(head)
    for path in sys.argv[1:-1]:
        secs, about, card = read(path, rates)
        cards.add(card)
        for m in rates:
            for c in (0, 1):
                s, a = total(secs, m, c)
                if a > s:
                    sys.exit(f"{path}: MCS{m}: {a} arrived of {s} sent. Is {rates} the sender's list, in its order?")
        print(f"{path}: {about}")
        if secs:
            turns.append(secs)
            print(f"{'':14}{shares(secs, rates)}")
    if len(cards) > 1:
        sys.exit(f"these are {len(cards)} cards, {sorted(map(str, cards))}: a call for each")
    if not turns:
        sys.exit("nothing was heard")
    every = [s for t in turns for s in t]
    print(f"\nby signal     {head[14:]}")
    for r in sorted({level(s) for s in every}, reverse=True):
        here = [s for s in every if level(s) == r]
        print(f"{r:>4} dBm {len(here):>3} s{shares(here, rates)}")
    rnd = random.Random(1)
    draws = [redraw(turns, rnd) for _ in range(REDRAWS)]
    print()
    seen = []
    for m in rates:
        where = at_limit(turns, m)
        n = sum((t, level(x)) in where for t, secs in enumerate(turns) for x in secs)
        b, l = (100 * a / s if s else 0 for s, a in (total(every, m, c) for c in (0, 1)))
        if n < 2 * BLOCK:
            print(f"MCS{m}  nothing to compare: at its limit for only {n} s ({b:.1f} / {l:.1f} % over all)")
            continue
        diff = more(turns, m, where)
        d = sorted(y for y in (more(s, m, where) for s in draws) if y is not None)
        lo, hi = d[len(d) // 200], d[-1 - len(d) // 200]
        word = "BETTER" if lo > 0 and diff >= LEAST else "WORSE" if hi < 0 and diff <= -LEAST else "no difference shown"
        seen.append(word)
        print(f"MCS{m}  LDPC {word}: {diff:+.1f} frames of 100 ({lo:+.1f} to {hi:+.1f}), at its limit for {n} s")
    up, down = seen.count("BETTER"), seen.count("WORSE")
    print("OVERALL: " + ("this log cannot tell, no rate was at its limit for long" if not seen else "MIXED, better at one rate and worse at another: look at the tables" if up and down else
                         "LDPC is better" if up > 1 else "LDPC is WORSE" if down > 1 else
                         "one rate alone, which chance can do: not shown" if up or down else "no difference shown") + "\n")
    for m in rates:
        g = fit(every, m)
        x = sorted(y for y in (fit(sum(s, []), m) for s in draws[:100]) if y is not None) if g is not None else []
        if len(x) < 90 or x[-6] - x[5] > 4:
            b, l = ([100 * a / s if s else 0 for s, a in [total(every, m, c)]][0] for c in (0, 1))
            why = "nearly all arrived" if min(b, l) > 97 else "nearly none arrived" if max(b, l) < 3 else "the log does not pin it down"
            print(f"MCS{m}  no dB figure: {why} ({b:.1f} / {l:.1f} %)")
        else:
            print(f"MCS{m}  LDPC's lead: about {g:+.1f} dB (rough)")


if __name__ == "__main__":
    main()
