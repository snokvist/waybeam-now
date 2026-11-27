#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""BENCH cell B2, the live swap: POST /mode on the ground's health page (this
host, :8093), then time the camera's cap (its /live) and venc's bitrate and
payload size (venc's API on port 80) by polling every ~10 ms for up to 2 s.
One NDJSON line per swap. Reduce the video with tools/rtpcap.py.
usage: tools/bench_mode_swap.py CAMERA_HOST OUT.ndjson [cycles=10] [hold_s=20]"""
import json, sys, time, urllib.request

GROUND = "http://127.0.0.1:8093"
CAM = f"http://{sys.argv[1]}:8093"
VENC = f"http://{sys.argv[1]}"
out = open(sys.argv[2], "a", buffering=1)
cycles = int(sys.argv[3]) if len(sys.argv) > 3 else 10
hold = float(sys.argv[4]) if len(sys.argv) > 4 else 20.0
MODES = {12000: 2200, 8000: 1400}


def get(url):
    with urllib.request.urlopen(url, timeout=1) as r:
        return json.loads(r.read())


def log(**kw):
    kw["wall"] = round(time.time(), 4)
    out.write(json.dumps(kw) + "\n")


def swap(kbps):
    t0 = time.monotonic()
    w0 = time.time()
    try:
        req = urllib.request.Request(f"{GROUND}/mode?kbps={kbps}", method="POST")
        ans = urllib.request.urlopen(req, timeout=2).read().decode().strip()
    except Exception as e:
        ans = f"error {e}"
    t_post = time.monotonic() - t0
    t_cam = t_rate = t_size = None
    while time.monotonic() - t0 < 2.0 and None in (t_cam, t_rate, t_size):
        try:
            if t_cam is None and get(f"{CAM}/live").get("cap") == kbps:
                t_cam = time.monotonic() - t0
            if t_rate is None and get(f"{VENC}/api/v1/get?video0.bitrate")["data"]["value"] == kbps:
                t_rate = time.monotonic() - t0
            if t_size is None and get(f"{VENC}/api/v1/get?outgoing.maxPayloadSize")["data"]["value"] == MODES[kbps]:
                t_size = time.monotonic() - t0
        except Exception as e:
            log(ev="poll_err", err=str(e))
        time.sleep(0.01)
    log(ev="swap", kbps=kbps, post_wall=round(w0, 4), answer=ans, post_ms=round(t_post * 1e3, 1),
        cam_ms=t_cam and round(t_cam * 1e3, 1), venc_rate_ms=t_rate and round(t_rate * 1e3, 1),
        venc_size_ms=t_size and round(t_size * 1e3, 1))
    while time.monotonic() - t0 < hold:
        time.sleep(0.2)


for i in range(cycles):
    swap(12000)
    swap(8000)
log(ev="done")
