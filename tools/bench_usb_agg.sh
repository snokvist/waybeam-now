#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# BENCH cell B4 (D41), one arm: restart the camera's now_link from
# CAMERA:/tmp/now_link with the service's arguments (any --usb-agg removed)
# plus --usb-agg on|off; wait for the link and SETTLE_S more (default 15);
# then 60 s of the ground's --video-out pcap (udp 5600 on lo), a 50/s ping
# over the tunnel to 10.5.0.1 and tools/bench_size_arm.py, into DIR/LABEL.*.
# Needs root on the camera (ssh BatchMode), sudo here, and this host's ground
# running. The service is left stopped: start it again after the last arm.
# Reduce: tools/bench_usb_agg_reduce.py DIR LABEL...
# usage: tools/bench_usb_agg.sh CAMERA_HOST DIR LABEL on|off
set -u
[ $# -eq 4 ] && { [ "$4" = on ] || [ "$4" = off ]; } || { echo "usage: $0 CAMERA_HOST DIR LABEL on|off"; exit 2; }
CAM=$1 D=$2 LABEL=$3 AGG=$4
T=$(cd "$(dirname "$0")" && pwd)
cam() { ssh -o BatchMode=yes "root@$CAM" "$@" 2>/dev/null; }
mkdir -p "$D"
# The service's command line, once (later arms reuse it), from exactly one now_link.
if [ ! -s "$D/camera.args" ]; then
	cam 'set -- $(pidof now_link); [ $# -eq 1 ] && tr "\0" "\n" < /proc/$1/cmdline' |
		sed '1d' | awk 'skip { skip = 0; next } $0 == "--usb-agg" { skip = 1; next } { printf "%s ", $0 }' > "$D/camera.args"
fi
ARGS=$(cat "$D/camera.args")
[ -n "$ARGS" ] || { rm -f "$D/camera.args"; echo "need exactly one now_link running on $CAM"; exit 1; }
trap 'cam "killall -INT now_link"' EXIT
cam "/etc/init.d/S96waybeam-now stop >/dev/null 2>&1; killall -INT now_link; sleep 2;
	(timeout -k 5 -s INT 150 /tmp/now_link $ARGS --usb-agg $AGG > /tmp/b4.out 2> /tmp/b4.err &)"
i=0
until curl -s -m 1 "http://$CAM:8093/health" | grep -q '"link_up":true'; do
	i=$((i + 1)); [ $i -gt 30 ] && { echo "$LABEL: link not up"; exit 1; }; sleep 0.5
done
sleep "${SETTLE_S:-15}"
echo "{\"ev\":\"arm\",\"label\":\"$LABEL\",\"agg\":\"$AGG\",\"wall\":$(date +%s.%N)}" >> "$D/arms.ndjson"
sudo timeout 62 tcpdump -i lo -s 64 -w "$D/$LABEL.pcap" udp port 5600 2> "$D/$LABEL.tcpdump.err" &
sudo timeout 61 ping -D -i 0.02 10.5.0.1 > "$D/$LABEL.ping.txt" 2>&1 &
python3 "$T/bench_size_arm.py" "$CAM" "$LABEL" 60 "$D/$LABEL.arm.ndjson" > /dev/null
wait
sudo chown "$(id -un)" "$D/$LABEL.pcap"
echo "$LABEL done"
