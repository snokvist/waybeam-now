#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""BCC against LDPC from now_bench --ldpc alt runs, recounted from the per-second lines.

usage: tools/ldpc_ab.py SENDER.ndjson RECEIVER.ndjson [SENDER RECEIVER ...]

One line per pair. "first" is the share of the sender's unicast frames whose first airing the
receiver decoded (no Retry bit), so the retries do not hide the coding. The receiver must start
before the sender and outlast it. The share is a few frames off at the edges, the same for both
codings, since they alternate. +- is the 95 % half-width of the difference.
"""
import json
import sys


def load(path):
    up, secs = {}, []
    for line in open(path, errors="replace"):
        if not line.startswith("{"):
            continue
        try:
            d = json.loads(line)
        except json.JSONDecodeError:
            continue
        if d.get("ev") == "up":
            up = d
        elif d.get("ev") == "sec":
            secs.append(d)
    return up, secs


def total(secs, coding, key):
    return sum(s["coding"][coding][key] for s in secs)


def main(a):
    if not a or len(a) % 2:
        sys.exit(__doc__)
    print(f"{'sender>receiver':21} {'mcs':>3} {'qdB':>5} {'rssi':>6} {'sent':>6} | first%: {'BCC':>5} {'LDPC':>5} "
          f"{'diff':>6} {'+-':>4} | after retries%: {'BCC':>5} {'LDPC':>5} | flag BCC/LDPC")
    for tx, rx in zip(a[::2], a[1::2]):
        u, ts = load(tx)
        v, rs = load(rx)
        if not ts or not rs:
            print(f"{tx}: no per-second lines at one end")
            continue
        n = [total(ts, c, "sent") for c in ("bcc", "ldpc")]
        f = [total(rs, c, "first") for c in ("bcc", "ldpc")]
        d = [total(rs, c, "delivered") for c in ("bcc", "ldpc")]
        g = [total(rs, c, "flagged") for c in ("bcc", "ldpc")]
        w = sum(s["rx"]["heard"] for s in rs)
        rssi = sum(s["rx"]["rssi"] * s["rx"]["heard"] for s in rs) / w if w else 0
        p = [x / y if y else 0 for x, y in zip(f, n)]
        q = [100 * x / y if y else 0 for x, y in zip(d, n)]
        ci = 196 * sum(max(x * (1 - x), 0) / y for x, y in zip(p, n) if y) ** 0.5
        print(f"{u['chip'] + '>' + v['chip']:21} {u['mcs']:>3} {u['txpwr_qdb']:>5} {rssi:>6.1f} {sum(n):>6} |         "
              f"{100 * p[0]:>5.1f} {100 * p[1]:>5.1f} {100 * (p[1] - p[0]):>+6.1f} {ci:>4.1f} |                 "
              f"{q[0]:>5.1f} {q[1]:>5.1f} | {g[0]}/{g[1]}")


if __name__ == "__main__":
    main(sys.argv[1:])
