#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Reduce BENCH cell B4 arms (tools/bench_usb_agg.sh), one line each:
video datagrams/s, frames per USB transfer (camera tx.usb_frames /
tx.usb_urbs), now_link and venc CPU ms/s, USB interrupts/s, venc held ms/s,
send and queue-wait maxima, the camera's link-judged losses and retries, the
ground's duplicates, the video's sequence gaps, missing packets and damaged
frames (tools/rtpcap.py), and the tunnel ping's p50/p99 and replies.
usage: tools/bench_usb_agg_reduce.py DIR LABEL..."""
import json
import os
import re
import subprocess
import sys

d = sys.argv[1]
rtpcap = os.path.join(os.path.dirname(os.path.abspath(__file__)), "rtpcap.py")
print(f"{'arm':10} {'vid/s':>6} {'fr/urb':>6} {'nl_ms':>6} {'venc':>5} {'usbirq':>6} {'held':>5} {'sendmx':>6} {'waitmx':>6} "
      f"{'lost':>4} {'retry':>5} {'dup':>4} {'gaps':>4} {'miss':>4} {'dmg':>4} {'rtt50':>5} {'rtt99':>5} {'pings':>5}")
for label in sys.argv[2:]:
    rows = [json.loads(x) for x in open(f"{d}/{label}.arm.ndjson")]
    s = [x for x in rows if x["ev"] == "sample" and x.get("cam") and x.get("ground")]
    a = rows[-1]
    c0, c1, g0, g1 = s[0]["cam"], s[-1]["cam"], s[0]["ground"], s[-1]["ground"]

    def dc(o, k):
        return c1[o][k] - c0[o][k]

    fr = dc("tx", "usb_frames") / max(1, dc("tx", "usb_urbs"))
    r = subprocess.run([sys.executable, rtpcap, f"{d}/{label}.pcap"], capture_output=True, text=True).stdout
    gaps = re.search(r"seq_gaps (\d+) missing_pkts (\d+)", r)
    dmg = re.search(r"damaged_frames (\d+)", r).group(1)
    rtt = sorted(float(x) for x in re.findall(r"time=([\d.]+) ms", open(f"{d}/{label}.ping.txt").read()))

    def p(q):
        return rtt[min(len(rtt) - 1, int(q * len(rtt)))]

    print(f"{label:10} {a['tx_video_per_s']:6.0f} {fr:6.2f} {a['cpu_now_link_ms_s']:6.0f} {a['cpu_venc_ms_s']:5.0f} "
          f"{a['usb_irq_per_s']:6.0f} {a['held_ms_per_s']:5.0f} {a['send_max_us_max']:6} "
          f"{max(x['cam']['tx']['wait_max_ms'] for x in s):6} {dc('tx', 'lost'):4} {dc('tx', 'retried'):5} "
          f"{g1['rx']['dup'] - g0['rx']['dup']:4} {gaps.group(1):>4} {gaps.group(2):>4} {dmg:>4} {p(0.5):5.1f} {p(0.99):5.1f} {len(rtt):5}")
