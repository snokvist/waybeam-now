#!/bin/bash
# check3.sh <outdir> <tx adapter> <rx adapter>: now_link both ends, 700 x 1412 B/s for 20 s;
# the receiving now_link is stopped ~4 s into the video and restarted ~0.5 s later (a peer restart).
cd "$(dirname "$0")/../../.."; D=$1; TX=$2; RX=$3; B=build/now_link; APP=tools/dgram_app.py; mkdir -p $D
RXA="--adapter $RX --role 1 --txpwr-qdb -40 --video-out udp://127.0.0.1:5600"
sudo timeout -k 2 34 python3 $APP recv udp://127.0.0.1:5600 --duration 32 > $D/app-rx.json &
sleep 0.5
sudo timeout -k 2 12 $B $RXA > $D/rx1.ndjson 2> $D/rx1.err & R1=$!
sudo timeout -k 2 33 $B --adapter $TX --role 0 --txpwr-qdb -40 --video-in @venc-video > $D/tx.ndjson 2> $D/tx.err &
sleep 8
sudo timeout -k 2 22 python3 $APP send @venc-video --pps 700 --len 1412 --duration 20 > $D/app-tx.json &
wait $R1; sleep 0.5
sudo timeout -k 2 20 $B $RXA > $D/rx2.ndjson 2> $D/rx2.err
wait; cat $D/app-tx.json $D/app-rx.json
python3 - $D <<'PY'
import json,sys
t=[json.loads(l) for l in open(sys.argv[1]+'/tx.ndjson') if '"ev":"sec"' in l]
print('down secs',[x['t'] for x in t if not x['link_up']],'expired',t[-1]['in']['expired_video'],'overflow',t[-1]['in']['overflow_video'],
      'tx delivered',t[-1]['tx']['delivered'],'tx lost',t[-1]['tx']['lost'],'lost per sec',[x['tx']['lost'] for x in t][-1] and sorted(set(x['tx']['lost'] for x in t)))
PY
