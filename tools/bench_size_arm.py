#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""BENCH cell B2, what the datagram size costs the camera: one steady arm.
A snapshot of the camera's /proc over ssh (root, BatchMode) at each end
(uptime, intr, ctxt, the xhci line, utime+stime of now_link, venc and
wbn_venc at 100 ticks/s), both ends' /health once a second in between.
Appends every sample and prints the reduced arm.
usage: tools/bench_size_arm.py CAMERA_HOST LABEL SECONDS OUT.ndjson"""
import json, subprocess, sys, time, urllib.request

host, label, secs, path = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]
CAM, GROUND, VENC = f"http://{host}:8093", "http://127.0.0.1:8093", f"http://{host}"
SNAP = ("cat /proc/uptime; grep -E '^(intr|ctxt) ' /proc/stat | cut -d' ' -f1,2; grep xhci /proc/interrupts; "
        "for p in now_link waybeam wbn_venc; do i=$(pidof $p); [ -n \"$i\" ] && echo $p $(cut -d' ' -f14,15 /proc/$i/stat); done")
out = open(path, "a", buffering=1)


def snap():
    r = subprocess.run(["ssh", "-o", "BatchMode=yes", f"root@{host}", SNAP], capture_output=True, text=True, timeout=15)
    d = {}
    for l in r.stdout.splitlines():
        f = l.split()
        if not f:
            continue
        if "." in f[0] and len(f) == 2 and d.get("uptime") is None:
            d["uptime"] = float(f[0])
        elif f[0] in ("intr", "ctxt"):
            d[f[0]] = int(f[1])
        elif "xhci" in l:
            d["usb_irq"] = int(f[1]) + int(f[2])
        elif f[0] in ("now_link", "waybeam", "wbn_venc"):
            d["cpu_" + f[0]] = int(f[1]) + int(f[2])
    return d


def get(u):
    with urllib.request.urlopen(u, timeout=1) as r:
        return json.loads(r.read())


cfg = {f: get(f"{VENC}/api/v1/get?{f}")["data"]["value"] for f in ("video0.bitrate", "outgoing.maxPayloadSize", "video0.fps")}
a = snap()
out.write(json.dumps({"ev": "arm_start", "label": label, "wall": time.time(), "snap": a, "venc": cfg}) + "\n")
cams, grds = [], []
t0 = time.monotonic()
while time.monotonic() - t0 < secs:
    tick = time.monotonic()
    try:
        c, g = get(f"{CAM}/health"), get(f"{GROUND}/health")
        cams.append(c); grds.append(g)
        out.write(json.dumps({"ev": "sample", "label": label, "wall": time.time(), "cam": c, "ground": g}) + "\n")
    except Exception as e:
        out.write(json.dumps({"ev": "sample_err", "err": str(e)}) + "\n")
    time.sleep(max(0, 1 - (time.monotonic() - tick)))
b = snap()
out.write(json.dumps({"ev": "arm_end", "label": label, "wall": time.time(), "snap": b}) + "\n")

dt = b["uptime"] - a["uptime"]
HZ = 100
c0, c1 = cams[0], cams[-1]
# /live is the per-second line: counters there are cumulative since start
def d(k1, k2):
    return c1[k1][k2] - c0[k1][k2]
span = c1["t"] - c0["t"]
res = {
    "label": label, "venc": cfg, "secs": round(dt, 1),
    "tx_video_per_s": round(d("tx", "video") / span, 1),
    "retry_share": round(d("tx", "retried") / max(1, d("tx", "delivered")), 4),
    "cpu_now_link_ms_s": round((b["cpu_now_link"] - a["cpu_now_link"]) * 1000 / HZ / dt, 1),
    "cpu_venc_ms_s": round((b["cpu_waybeam"] - a["cpu_waybeam"]) * 1000 / HZ / dt, 1),
    "cpu_wbn_venc_ms_s": round((b.get("cpu_wbn_venc", 0) - a.get("cpu_wbn_venc", 0)) * 1000 / HZ / dt, 1) if "cpu_wbn_venc" in a else None,
    "intr_per_s": round((b["intr"] - a["intr"]) / dt), "ctxt_per_s": round((b["ctxt"] - a["ctxt"]) / dt),
    "usb_irq_per_s": round((b["usb_irq"] - a["usb_irq"]) / dt),
    "send_max_us_max": max(c["tx"]["send_max_us"] for c in cams),
    "held_ms_per_s": round(d("in", "held_ms") / span, 1),
    "ground_busy_pct_mean": round(sum(g["busy"]["pct"] for g in grds) / len(grds), 1),
    "ground_rx_video_per_s": round((grds[-1]["rx"]["video"] - grds[0]["rx"]["video"]) / (grds[-1]["t"] - grds[0]["t"]), 1),
    "cam_cap": c1.get("capacity_kbps"), "link_up_all": all(c["link_up"] for c in cams),
}
out.write(json.dumps({"ev": "arm", **res}) + "\n")
print(json.dumps(res, indent=1))
