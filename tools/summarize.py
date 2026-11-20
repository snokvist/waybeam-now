#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Reduce now_bench NDJSON logs to the numbers docs/BENCH.md records.

usage: tools/summarize.py RUN_DIR_OR_FILE...

Every *.ndjson file is one end of one run. Only now_bench's own lines
("ev": "up" | "sec" | "summary") are read; devourer's own events on the same
stdout are skipped. Numbers are recounted from the
raw per-second lines, not trusted from the summary line, except the
percentiles, which only the summary holds over the whole run.

Steady state is the seconds with the link up and at least 90 % of the
run's median per-second count of peer receipts (10/s before 2026-11-20, 40/s after). The
summary-line percentiles (send_us, lat_us) cover the WHOLE run, edges
included: a peer that leaves first shows up there as full retry chains.
"""
import json
import pathlib
import sys


def load(path):
    up, secs, summ = None, [], None
    for line in path.read_text(errors="replace").splitlines():
        if not line.startswith("{"):
            continue
        try:
            d = json.loads(line)
        except json.JSONDecodeError:
            continue
        ev = d.get("ev")
        if ev == "up":
            up = d
        elif ev == "sec":
            secs.append(d)
        elif ev == "summary":
            summ = d
    return up, secs, summ


def mean(xs):
    return sum(xs) / len(xs) if xs else 0.0


def summarize(path):
    up, secs, summ = load(path)
    if not up:
        return f"{path}: no 'up' line (bring-up failed?)"
    # Steady state only: the two ends start and stop seconds apart, so use the
    # seconds in which the link was up and the peer's receipts arrived for the
    # whole second (>= 90 % of the median second: the receipt rate changed from
    # 10/s to 40/s on 2026-11-20). The first second is always dropped.
    rc = sorted(s["rx"]["receipts"] for s in secs)
    full = 0.9 * rc[len(rc) // 2] if rc else 0
    core = [s for s in secs[1:] if s["tx"]["link_up"] and s["rx"]["receipts"] >= full]
    tx = [s["tx"] for s in core]
    rx = [s["rx"] for s in core]
    txr = [s["txr"] for s in core]
    delivered = sum(t["delivered"] for t in tx)
    lost = sum(t["lost"] for t in tx)
    retried = sum(t["retried"] for t in tx)
    sent = sum(t["data"] for t in tx)
    txr_n = sum(t["n"] for t in txr)
    airings = sum(t["airings_mean"] * t["n"] for t in txr)
    rates = {}
    for t in txr:
        for k, v in t["rates"].items():
            rates[k] = rates.get(k, 0) + v
    down = sum(1 for t in tx if not t["link_up"])
    out = {
        "file": str(path),
        "chip": up["chip"],
        "adapter": up["adapter"],
        "role": up["role"],
        "mcs": up["mcs"],
        "pps": up["pps"],
        "len": up["len"],
        "retry": up.get("retry"),
        "lifetime_us": up.get("lifetime_us"),
        # First-design logs (before 2026-11-20's redesign) carry these instead.
        "pacer": up.get("pacer"),
        "inflight": up.get("inflight"),
        "ack": up["ack"],
        "txpwr_qdb": up["txpwr_qdb"],
        "secs_total": len(secs),
        "secs_used": len(core),
        "secs_link_down": down,
        "tx_sent_per_s": round(sent / len(core), 1) if core else 0,
        "tx_goodput_kbps_mean": round(mean([t["goodput_kbps"] for t in tx])),
        "tx_delivered": delivered,
        "tx_lost": lost,
        "tx_loss_permille": round(1000 * lost / (delivered + lost), 3) if delivered + lost else None,
        "tx_retry_share": round(retried / delivered, 4) if delivered else None,
        "tx_send_fail": sum(t["send_fail"] for t in tx),
        "tx_in_flight_max": max([t.get("in_flight_max", 0) for t in tx], default=0),
        "rx_goodput_kbps_mean": round(mean([r["goodput_kbps"] for r in rx])),
        "rx_heard": sum(r["heard"] for r in rx),
        "rx_retry_any": sum(r["retry_any"] for r in rx),
        "rx_retry_first": sum(r["retry_first"] for r in rx),
        "rx_dup": sum(r["dup"] for r in rx),
        "rx_q_drop": sum(r["q_drop"] for r in rx),
        "rx_rssi_mean": round(mean([r["rssi"] for r in rx if r["heard"]]), 1),
        "txr_n": txr_n,
        "txr_airings_mean": round(airings / txr_n, 3) if txr_n else None,
        "txr_retry_drops": sum(t["retry_drops"] for t in txr),
        "txr_final_rates": rates,
    }
    if summ:
        for k in ("send_us_p50", "send_us_p99", "send_us_max", "lat_us_p50", "lat_us_p99", "lat_us_max",
                  "txr_retries_max"):
            out[k] = summ[k]
    else:
        out["note"] = "no summary line: the process did not exit cleanly"
    return json.dumps(out, indent=1)


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 64
    files = []
    for a in sys.argv[1:]:
        p = pathlib.Path(a)
        files += sorted(p.glob("*.ndjson")) if p.is_dir() else [p]
    for f in files:
        print(summarize(f))
    return 0


if __name__ == "__main__":
    sys.exit(main())
