---
name: bench-cell
description: Run a waybeam-now bench cell (docs/BENCH.md) on two USB adapters on this host and record the result. Use when asked to run cell 1/2/3, test an adapter pair, or measure the link on hardware.
argument-hint: "<cell> <adapterA> <adapterB>"
user-invocable: true
allowed-tools: Bash, Read, Edit
---

# Run a bench cell

Read `docs/BENCH.md` (the cell's method and kill line) and the bench rules
in `CLAUDE.md` first. Drive this **one short command at a time**.

## 1. Inventory

```bash
lsusb | grep -i 0bda
for d in /sys/bus/usb/devices/*-*; do [ -f $d/idVendor ] && [ "$(cat $d/idVendor)" = 0bda ] && echo "${d##*/} $(cat $d/idProduct) $(cat $d/speed)M"; done
```

Write each adapter as `VID:PID@bus-port`, where the sysfs name `6-1` means
bus 6, port 1. Say which two you will claim before you claim them.

## 2. Build and probe

Run `/build-test`. Then probe each adapter once:
```bash
sudo timeout -k 2 15 build/now_bench --adapter <spec> --role 0 --probe 2>&1 | grep '"ev":"up"'
```
A probe that prints no `up` line has failed. Read its stderr before going on.

## 3. Run

Make one log directory per cell and pair, e.g.
`bench/logs/2026-11-19-cell2-8733bu-8812bu/`. Start each end as its own
background command (`run_in_background`), role 1 first, with the same
`--duration`, `--channel` and `--link-id`. Each end gets a timeout 10 s
longer than its duration:

```bash
sudo timeout -k 2 40 build/now_bench --adapter <B> --role 1 <flags> --duration 30 > <dir>/r1-<chipB>-<label>.ndjson 2> <dir>/r1-<chipB>-<label>.err
sudo timeout -k 2 40 build/now_bench --adapter <A> --role 0 <flags> --duration 30 > <dir>/r0-<chipA>-<label>.ndjson 2> <dir>/r0-<chipA>-<label>.err
```

Flags per cell:

- **Cell 1** (Retry bit, A→B): A gets `--pps 200 --mcs 4`; B gets `--pps 0 --no-ack`.
  The control run is the same with B's responder armed (drop `--no-ack`).
  Then swap the roles.
- **Cell 2** (saturated, A→B, one run per MCS 2..5): A gets
  `--pps sat --mcs <m>` (plus `--tx-report` on an 88x2 sender); B gets
  `--pps 0`. Then swap. Keep the receiver running about 5 s longer than the
  sender: a sender left talking to nobody fills its chip.
- **Stock chip** for comparison: add `--lifetime-us 0` (data where devourer
  puts it, stock EDCA, no lifetime).
- **Retry-limit sweep** (D21): `--retry 3|7|16`.

Use near-field power: start with `--txpwr-qdb -40` on both ends and check
`rx.rssi` in the first `sec` line. Aim for -40 to -30 dBm.

While a run is going, don't poll. Wait for the background-completion
notice. If one end exits early, read its `.err` before anything else.

## 4. Reduce and record

```bash
python3 tools/summarize.py <dir>
```

Append one `docs/BENCH.md` `## Results` entry per pair and cell, using the
template in the file. A favourable number goes beside its counterpart.
Judge the result against the cell's kill line. If it overturns an
ARCHITECTURE §9 row, edit that row in the same commit, then stop and
report to the operator. Never touch a D row.

Commit the BENCH.md entry on a `bench/` branch. Raw logs stay local
(gitignored), so the entry names their path.
