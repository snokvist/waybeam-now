# CLAUDE.md

waybeam-now: a strictly 1:1, ESP-NOW-style 802.11 link layer on the devourer
userspace driver. Hardware-ACK delivery, MCS2–5 at 20 MHz, an 8 Mbit/s cap,
a 40 Hz receipt as its sensor (plus the chip's TX reports, for the health
report and a camera's early link-down, D49), and a capacity statement for whoever adapts the sender. Low-to-medium range, low latency, application-agnostic.
It sits beside the range-first links (waybeam-p2p, waybeam-link) and does not
replace them.

## Read first

| Doc | What it is |
|---|---|
| `docs/ARCHITECTURE.md` | The design: the operator's rulings (D1–D19), every best-guess number with the cell that overturns it (§9), guardrails (§10), the kill cells (§11) |
| `docs/WIRE.md` | Wire format v3, byte level, with the receiver rules (§7) and sender arithmetic (§8). **v3 is law** once frozen (see its version note) |
| `docs/BENCH.md` | The bench cells and `## Results`, the record |
| `docs/DISTRIBUTION.md` | The lean camera image, installing venc and waybeam-now by hand, the planned releases, and upstream follow-ups |

Design history before this repo: waybeam-p2p PR #23.

## Layout

- `include/now/` is the pure core: no devourer, no I/O, header comments are
  the contracts.
  - `wire.h`: codec, including the control tag (D29)
  - `siphash.h`: SipHash-2-4, the tag's MAC
  - `receiver.h`: WIRE §7
  - `sender.h`: WIRE §8 + link up/down
  - `queue.h`: the stream queues, control, video and RC (drop-oldest bounds, deadlines, priority)
  - `statement.h`: the capacity statement's reader (WIRE §9), plain C, shared
    with `wbn_venc`
  - `link.h`: one end of the link without the radio (all of the above wired
    together; `now_link` and `now_bench` drive it)
- `include/now/radio.h` and `src/radio.cpp` are the devourer glue, forked from
  waybeam-p2p. `include/now/sockets.h` and `src/sockets.cpp` are the Unix
  datagram socket glue (§7).
- `src/now_link.cpp` is the link itself: sockets in and out, both streams.
  `src/tunnel.h` and `src/tunnel.cpp` are the IP tunnel's glue (D32): the
  TUN interface, the packet classifier (RC slot, port 14550, bulk) and the
  rate caps. `src/state.h` and `src/state.cpp` are the state directory
  (D30/D31: the link id and channel files, the channel list, a pick; D39: a
  camera's mode, the `cap` file);
  `src/auto_rule.h` is the auto mode's rule without the radio (D46: the
  camera's rung from its receipts, set on the link from outside the core);
  `src/capabilities.h` is what an app may offer (the adapters, channels and
  modes, `now_link --capabilities`) and the range rule (D47);
  `src/ground_report.h` is a ground's rates and view-only reason for apps;
  `src/scan.h` is the ground's scan without the radio (D31: the dwell
  schedule, the settle window, one row per camera); `src/jump.h` is the
  synced jump without the radio (D32: arming, commit or revert).
  `include/now/health.h` is its health verdict (D25); `src/health_http.cpp`
  serves it and the page on :8093.
- `src/venc/` is `wbn_venc`, the camera's venc adaptor (D40): it reads the
  capacity statement and sets venc's bitrate, payload size and FEC over
  venc's API (its control socket, or HTTP). Its rule is
  `src/venc/venc_rule.h`, without sockets. It is outside the link and outside the core.
- `src/set/` is `wbn_set`, the camera's settings helper (D51): SETs from
  the ground, applied by the settings CGI. `src/tx_power.h` is the TX
  power (manual or auto, a trial, the limit: D51, D52) and
  `src/settings_text.h` the text's form, both in `now_link`.
- `include/now/fec.h` and `src/fec.cpp` are the ground's venc FEC filter
  (D3, coordination `protocols/venc-fec.md`); `src/rlc.cpp` is its RS codec,
  copied from waybeam-link (`now_fec`, outside the core).
- `include/now/h265_depay.h` and `src/h265_depay.cpp` (`now_h265`) turn RTP
  H.265 into access units, for ground apps; `now_link` does not use them.
- `src/now_bench.cpp` is the bench tool (cells 1/2; `--retry` and
  `--lifetime-us` for the D21 sweep, `--lifetime-us 0` for the stock chip).
- `tests/` holds the headless unit tests, labelled `now`.
- `tools/summarize.py` reduces bench NDJSON; `tools/dgram_app.py` is a
  stand-in application for `now_link`'s sockets. `tools/rtpcap.py` reduces a
  pcap of `--video-out`; `tools/bench_mode_swap.py`, `bench_size_arm.py` and
  `bench_fec_mute.py` drive BENCH cells B2 and B3 against a camera;
  `bench_usb_agg.sh` and `bench_usb_agg_reduce.py` cell B4;
  `ldpc_ab.py` and `ldpc_walk.py` compare BCC and LDPC (`now_bench --ldpc alt`).
- `third_party/devourer` is vendored. **Never edit it.** Provenance is in
  `third_party/README.md`.


## Build and test

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build 2>&1 | grep -E 'warning:|error' | grep -v /third_party/ | head -30
ctest --test-dir build -L now --output-on-failure
```

Or use the `/build-test` skill.

## Rules

- `ctest -L now` stays green. Build warnings outside `third_party/` are
  errors (CI fails on them).
- The D rows in ARCHITECTURE §2 are the operator's rulings. Never add,
  change or drop one without the operator. Everything else is a best guess,
  and the bench may overturn it.
- WIRE does not change within a version. A change is a new version number, never a flag. v3 is
  being completed (proposal #41: RC slot and link command); until it is frozen both ends run the
  same build.
- If a bench result contradicts a doc, change the doc in the same commit
  (the §9 row and the BENCH.md entry). Then stop and report before any
  design change.
- Never quote a favourable number without its adversarial counterpart in
  the same breath. Recount numbers from the raw per-second lines; don't
  trust summaries.
- Guardrails (ARCHITECTURE §10): let the chip deliver and expire; the host
  orders, prioritises, watches liveness and counts, and never throttles on
  feedback. One fixed rate per stream, one beacon that never gates DATA, two
  streams. The core is about 1k lines; if it grows, ask what crept in.
- devourer is vendored unmodified from upstream OpenIPC/devourer (since
  2026-11-24; the snokvist fork is retired). A devourer change goes upstream
  as a PR when the operator says so, then into `third_party/devourer` as a
  recorded bump (`third_party/README.md`). Never edit the vendored tree.
- Never commit to `main`. Use a branch (`feature/`, `fix/`, `bench/`) and a PR.
  Stage paths explicitly (no `git add -u`/`-A`).

## Bench rules

The adapters are real, the bench is shared, and these rules come from
sessions that went wrong. The procedure is the `/bench-cell` skill.

- **One short command at a time.** Start a process, then check it. No
  chained `sleep`/`until`/`pkill` scripts: they self-destruct and hide
  results.
- Every radio process runs as `sudo timeout -k 2 <secs> build/now_bench ...`
  (devourer needs root on this host). Use a hard `timeout`, never an
  open-ended run.
- Long runs (a two-end cell) start with `run_in_background`, one process per
  end. Read the NDJSON files afterwards.
- Say which adapter you are about to claim before you claim it. The
  operator may be using the bench in parallel. A process that stops with no
  cause you can see is usually them, so ask before treating it as a bug.
- Name adapters `VID:PID@bus-port` (from `lsusb -t` or `/sys/bus/usb/devices`).
  Two adapters with the same VID:PID must be told apart by bus-port.
- Near field: receivers can overload at arm's length. Start with a negative
  `--txpwr-qdb` and log `rx.rssi`. The power step differs per chip
  (ARCHITECTURE §8), so set power by the RSSI reading, not by the number.
- 5 GHz only, 20 MHz. Prefer UNII-1/2 channels (36, 100).
- Recording a result means four things: a raw-log path, numbers recounted
  by `tools/summarize.py`, the counterpart, and the verdict against the
  cell's kill line.

## Delegation

- Use Codex or Flash for independent reviews of a diff. Review with one
  agent, not several.
- Keep wire/receiver/sender changes and bench verdicts in the main session.
