#!/bin/bash
# trial.sh <tag> <sender 733|812> <noack 0|1> [knobs: data_be fast lifetime_us]
T=/tmp/claude-1000/-home-snokvist-dev-waybeam-coordination/052d2f98-8e5a-4409-ac0b-c07abb7389b7/scratchpad/trial
B=$T/src/build/now_bench; D=$T/logs/$1; mkdir -p $D
AEU=0bda:a81a@1-1; A812=0bda:b812@6-1
TX=$AEU; RX=$A812; TXR="--tx-report"
NA=""; [ "$3" = 1 ] && NA="--no-ack"
sudo env NOW_EXP_DUMP=1 timeout -k 2 16 $B --adapter $RX --role 1 --pps 0 $NA --txpwr-qdb -40 --duration 12 > $D/rx.ndjson 2> $D/rx.err &
sleep 1
sudo env NOW_TRIAL_DATA_BE=${4:-0} NOW_TRIAL_FAST_RETRY=${5:-0} NOW_TRIAL_LIFETIME_US=${6:-0} timeout -k 2 14 $B --adapter $TX --role 0 --pps 500 $TXR --txpwr-qdb -48 --duration 10 > $D/tx.ndjson 2> $D/tx.err
wait
python3 - $D <<'PY'
import json,sys,collections,statistics as st
D=sys.argv[1]
s=[json.loads(l) for l in open(D+'/tx.ndjson') if '"ev":"sec"' in l][1:-1]
r=[json.loads(l) for l in open(D+'/rx.ndjson') if '"ev":"sec"' in l]
fr=collections.defaultdict(list)
for l in open(D+'/rx.err'):
    if l.startswith('D '):
        _,c,_,t=l.split(); fr[int(c)].append(int(t))
ch=[max(v)-min(v) for v in fr.values() if len(v)>=10]
lat=sorted(x['rx']['lat_us_p50'] for x in r if x['rx']['delivered'])
rates=collections.Counter()
for x in r:
    for k,v in x['rx'].get('rates_retry',{}).items(): rates[k]+=v
print(D.split('/')[-1],'| sent',sum(x['tx']['data'] for x in s),'| rx delivered',sum(x['rx']['delivered'] for x in r),
      '| chain p50 ms',round(st.median(ch)/1000,1) if ch else '-','| lat p50 ms',round(lat[len(lat)//2]/1000,2) if lat else '-',
      'p99max ms',round(max(x['rx']['lat_us_p99'] for x in r)/1000,1),'| retry rates',dict(rates))
PY
grep -h -i 'error\|exception\|refus' $D/tx.err | grep -v 'DIG\|09a4' | head -2
