#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""BENCH cell B3, one run: mute this host's ground (now_link --mute-usr1) for
2 s every 30 s from 15 s on, poll venc's outgoing.fec every 200 ms, read the
ground's FEC counters at both ends, and capture its --video-out (udp 5600 on
lo). Writes DIR/LABEL.ndjson and DIR/LABEL.pcap; needs sudo for kill and
tcpdump. Reduce with tools/rtpcap.py DIR/LABEL.pcap DIR/LABEL.ndjson
--win-before 0 --win-after 4.
usage: tools/bench_fec_mute.py CAMERA_HOST LABEL SECONDS DIR"""
import json, subprocess, sys, time, urllib.request

host, label, secs, d = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]
GROUND, CAM, VENC = "http://127.0.0.1:8093", f"http://{host}:8093", f"http://{host}"
out = open(f"{d}/{label}.ndjson", "w", buffering=1)


def get(u):
    with urllib.request.urlopen(u, timeout=1) as r:
        return json.loads(r.read())


def log(**kw):
    kw["wall"] = round(time.time(), 4)
    out.write(json.dumps(kw) + "\n")


# the now_link started with --mute-usr1 (not a sudo or timeout wrapper, not another now_link)
pids = [p for p in subprocess.run(["pidof", "now_link"], capture_output=True, text=True).stdout.split()
        if b"--mute-usr1" in open(f"/proc/{p}/cmdline", "rb").read().split(b"\0")]
if len(pids) != 1:
    sys.exit(f"want one now_link with --mute-usr1, found {len(pids)}")
pid = pids[0]
cap = subprocess.Popen(["sudo", "timeout", "-k", "2", str(secs + 3), "tcpdump", "-n", "-i", "lo", "-s", "64",
                        "-w", f"{d}/{label}.pcap", "udp", "port", "5600"], stderr=subprocess.DEVNULL)
time.sleep(1)
g0, c0 = get(f"{GROUND}/health"), get(f"{CAM}/health")
fec = get(f"{VENC}/api/v1/get?outgoing.fec")["data"]["value"]
log(ev="start", label=label, venc_fec=fec, ground_fec=g0["fec"], cam_cap=c0["capacity_kbps"],
    bitrate=get(f"{VENC}/api/v1/get?video0.bitrate")["data"]["value"])
t0 = time.monotonic()
mutes = [(15 + 30 * k, 17 + 30 * k) for k in range(100) if 17 + 30 * k < secs - 5]
pending = sorted([(a, "mute") for a, _ in mutes] + [(b, "unmute") for _, b in mutes])
while time.monotonic() - t0 < secs:
    el = time.monotonic() - t0
    while pending and el >= pending[0][0]:
        _, what = pending.pop(0)
        subprocess.run(["sudo", "kill", "-USR1", pid])
        log(ev=what)
    try:
        f = get(f"{VENC}/api/v1/get?outgoing.fec")["data"]["value"]
        if f != fec:
            fec = f
            log(ev="venc_fec", on=f)
    except Exception as e:
        log(ev="poll_err", err=str(e))
    time.sleep(0.2)
g1 = get(f"{GROUND}/health")
log(ev="end", ground_fec=g1["fec"], ground_t=g1["t"], ground_t0=g0["t"])
cap.wait()
