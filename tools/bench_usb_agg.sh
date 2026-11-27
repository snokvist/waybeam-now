#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# BENCH cell B4 (D41), one arm: restart the camera's now_link from
# CAMERA:/tmp/now_link with the running service's arguments, with or
# without --usb-agg; wait for the link; then 60 s of the ground's
# --video-out pcap (udp 5600 on lo), a 50/s ping over the tunnel to 10.5.0.1
# and tools/bench_size_arm.py, all into DIR/LABEL.*. Needs root on the camera
# (ssh BatchMode), sudo here, and this host's ground running. The service is
# left stopped: start it again after the last arm.
# Reduce: tools/bench_usb_agg_reduce.py DIR LABEL...
# usage: tools/bench_usb_agg.sh CAMERA_HOST DIR LABEL off|on
set -u
CAM=$1 D=$2 LABEL=$3
AGG=""
[ "$4" = on ] && AGG="--usb-agg"
T=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$D"
# The service's command line, once: later arms reuse it.
[ -s "$D/camera.args" ] || ssh -o BatchMode=yes "root@$CAM" 'tr "\0" " " < /proc/$(pidof now_link)/cmdline' 2>/dev/null |
	sed 's|^[^ ]*||' > "$D/camera.args"
ARGS=$(cat "$D/camera.args")
[ -n "$ARGS" ] || { echo "no now_link arguments from $CAM"; exit 1; }
ssh -o BatchMode=yes "root@$CAM" "/etc/init.d/S96waybeam-now stop >/dev/null 2>&1; killall -INT now_link 2>/dev/null; sleep 2;
	(timeout -s INT 110 /tmp/now_link $ARGS $AGG > /tmp/b4.out 2> /tmp/b4.err &)" 2>/dev/null
i=0
until curl -s -m 1 "http://$CAM:8093/health" | grep -q '"link_up":true'; do
	i=$((i + 1)); [ $i -gt 30 ] && { echo "$LABEL: link not up"; exit 1; }; sleep 0.5
done
sleep 5
echo "{\"ev\":\"arm\",\"label\":\"$LABEL\",\"agg\":\"$4\",\"wall\":$(date +%s.%N)}" >> "$D/arms.ndjson"
sudo timeout 62 tcpdump -i lo -s 64 -w "$D/$LABEL.pcap" udp port 5600 2> "$D/$LABEL.tcpdump.err" &
sudo timeout 61 ping -D -i 0.02 10.5.0.1 > "$D/$LABEL.ping.txt" 2>&1 &
python3 "$T/bench_size_arm.py" "$CAM" "$LABEL" 60 "$D/$LABEL.arm.ndjson" > /dev/null
wait
sudo chown "$(id -un)" "$D/$LABEL.pcap"
ssh -o BatchMode=yes "root@$CAM" "killall -INT now_link 2>/dev/null" 2>/dev/null
echo "$LABEL done"
