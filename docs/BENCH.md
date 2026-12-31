# waybeam-now bench record

The six cells of `docs/ARCHITECTURE.md` §11, in the order they can kill the
design, and the record of every run. `## Results` is the record: append,
never rewrite. A result that overturns a §9 guess changes that row in
ARCHITECTURE.md in the same commit, and stops for the operator before any
design change.

## Rig

- Host: the x86 dev host (.242). Both ends run on it as separate processes,
  one adapter each, so `lat_us` (handover to delivery, one monotonic clock)
  is meaningful. Up to three adapters may be plugged; a run claims only the
  ones it names (operator, 2026-11-21).
- Near field, no attenuator. Every number here is near field.
- Adapters are named `chip VID:PID@bus-port`. The four targets (D10):

| Chip | Part | VID:PID seen | Backend |
|---|---|---|---|
| RTL8733BU | RTL8733B | `0bda:f72b` | 8733B |
| RTL8812BU | RTL8822B | `0bda:b812` | Jaguar2 8822B |
| RTL8812CU | RTL8822C | — | Jaguar3 8822C |
| RTL8812EU | RTL8822E | — | Jaguar3 8822E |

- Tool: `build/now_bench` (`--help`). Raw logs under `bench/logs/<date>-cell<N>-<pair>/`
  (gitignored; one `<role>-<chip>-<mcs>.ndjson` per end per run), reduced
  with `tools/summarize.py <dir>`. Procedure: `.claude/skills/bench-cell/SKILL.md`.

## Cells

### Cell 1: the Retry bit

Set by each of the four as sender, seen by each as receiver. It is the
rate loop's only margin signal. **Method:** the receiving end runs with
`--no-ack`, so every unicast frame from the sender airs its whole retry
chain (17 airings). Pass: `rx_retry_any` is of the order of 16 per frame
heard, both directions. Control: the same run with the responder armed
shows `rx_retry_any` near 0. Kill: a sender whose retries never carry the
bit, or a receiver that never reports it.

### Cell 2: saturated 1400-byte unicast

Each sender chip, each rate MCS2–5, toward each responder. Pacer and
in-flight bound off (`--no-pacer --no-inflight`), in-flight logged.
Records goodput against §3, airings per frame (`tx.report` where the
sender has it), handover-to-delivery latency, `send_us`, the worst retry
chain, and whether retries stay at the frame's rate (`txr_final_rates`).
Kill line: MCS2 under 11.5 Mbit/s saturated toward any responder → the list
becomes MCS3–5. Worst chain over 20 ms on any sender → retry limit 8.

### Cell 3: the RTL8812BU as sender (D17)

720 unicast frames a second at MCS4 with its receive loop running, for 10
minutes, in-flight under 16.

### Cell 4: receive-callback and socket cost on the SSC338Q and CV610

Not runnable yet: needs the cross build and the sockets.

### Cell 5: dead, deaf and intermittent peer

Not runnable yet: needs the control stream.

### Cell 6: the envelope

Not runnable yet: needs the rate loop and an attenuator.

### The 12 mode (D39, D40): cells B1 to B3

B1 run 2026-11-27 on the RTL8812CU and the camera's RTL8733BU; MCS3 stays (operator). B2 and B3 run 2026-11-27 (`## Results`); `FEC=auto` is the default since B3 (operator).

- **B1: saturated 2200-byte unicast.** Cell 2 with `--len 2200`, the 12
  mode's standard datagram, at MCS3, 4 and 5 (and MCS2 for the record), each
  sender chip toward each responder. Records goodput against §3's
  estimates, airings per frame and the worst retry chain. Counterpart in
  the same session: the same rates at `--len 1400`, where cell 2 measured
  17.4 Mbit/s at MCS3.
  Kill line: MCS3 under 17.2 Mbit/s saturated at 2200 bytes (12 Mbit/s would
  need over 70 % of the air) → the 12 mode's floor is MCS4, or the mode
  goes. 2200 bytes no faster than 1400 → the 12 mode's size goes back to
  1400.
- **B2: the live swap.** `now_link` both ends with the key, real venc on
  .232 at home MCS4, `wbn_venc` running (or venc set by hand through
  `/api/v1/live/set`). `POST /mode?kbps=12000`, 20 s, `kbps=8000`, 20 s, ten
  times, with control at 50/s the other way. Records, per swap: the time
  from the POST to the camera's `mode` event and to venc's bitrate, frames
  lost or broken around it (the pcap of `--video-out`), and control p99 in
  the 12 phases.
  Kill line: a swap damages a frame other than through the one IDR it
  causes, takes over 1 s to reach venc, or control p99 passes 10 ms.
  **And what the datagram size costs the camera** (the operator,
  2026-11-27: airtime, interrupts and syscalls go by the frame, not only
  the saturated rate). Three steady arms of 60 s each on the same scene:
  the 8 mode at 1400 bytes, the 12 mode at 2200, and the 12 mode at 1400
  (`wbn_venc` stopped, venc set by hand). Records per arm, on the camera:
  frames a second handed to the radio (`tx.video`), CPU of `now_link` and
  of venc in ms/s (`/proc/<pid>/stat`), interrupts and context switches a
  second (`/proc/stat` `intr` and `ctxt`, and the USB controller's line in
  `/proc/interrupts`), `tx.send_max_us` and `in.held_ms`; on the ground:
  the home channel's busy share (`bp`) and the retry share.
  Decides the 12 mode's size with B1: 2200 bytes stays if it is at or under
  the 8 mode's camera cost and under the 1400-byte arm's airtime.
- **B3: FEC following the link.** `wbn_venc` with `FEC=auto` against
  `FEC=keep` with venc's FEC on, link up, retry 7, the lossiest pairing of
  D33's runs, both modes, the same scene motion. Records broken frames
  after the FEC filter, lost and rebuilt datagrams, and the FEC toggles and
  IDRs when the ground is muted (`--mute`) for 2 s every 30 s.
  Kill line: `auto` shows more broken frames than always-on beyond the
  spread between two runs of the same arm → the default stays `keep`.

- **B4: USB TX packing (D41).** .142's 8733BU to an 8812BU or 8812EU
  ground, a surveyed quiet channel, the 8 mode at 1400 bytes and the 12 mode
  at 2200; `--usb-agg` off, on, off, on, 60 s each. Records per arm: frames
  per USB transfer (Δ`tx.usb_frames` / Δ`tx.usb_urbs`, exactly 1.00 off), CPU of
  `now_link` in ms/s and USB interrupts a second (`tools/bench_size_arm.py`),
  the ground's `rx.dup`, the video's sequence gaps and damaged frames
  (`tools/rtpcap.py`), `tx.wait_max_ms`, and control RTT p99.
  Kill line: a damaged or duplicated frame the off arms do not show, RTT p99
  worse than the off arms' spread, or `now_link` CPU down less than 10 % →
  it stays off.

Not shown by these: the 3 dB that blind video gives up at MCS3 (near field
cannot show it; cell 6's attenuator can).

## Results

<!-- One entry per pair and cell:
### YYYY-MM-DD cell N: <sender chip> → <receiver chip>
- Adapters: <chip VID:PID@bus-port> ×2, channel, txpwr, commit.
- Raw logs: bench/logs/...; reduced with tools/summarize.py.
- Numbers (recounted from the per-second lines).
- Counterpart: what could make these numbers wrong.
- Verdict against the cell's kill line.
-->

### 2026-11-19 cells 1 and 2: RTL8733BU ↔ RTL8812BU (both directions)

- **Adapters**:
  - RTL8733BU `0bda:f72b@1-1.2` (USB 2, role 0)
  - RTL8812BU `0bda:b812@6-1` (USB 3, role 1)
- **Setup**: channel 36, HT20, `--txpwr-qdb -40` on both ends, near field,
  same desk. Binary from `8115f5e` (before the review fixes, none of which
  touch these measurements).
- **RSSI**: the 8822B hears the 8733BU at −33 dBm; the 8733BU hears the
  8822B at −46 dBm. That is a 13 dB asymmetry at the same −40 qdB setting,
  the per-chip power step of ARCHITECTURE §8.
- **Raw logs**:
  - `bench/logs/2026-11-19-smoke-8733bu-8812bu/` (the cell 1 control)
  - `.../2026-11-19-cell1-8733bu-8812bu/`
  - `.../2026-11-19-cell2-8733bu-8812bu/`
- Every number below is from `tools/summarize.py`, steady-state seconds only
  (link up, ≥ 9 peer receipts). Whole-run percentiles are marked as such.

**Cell 1 (the Retry bit): PASS in both directions on this pair.**

| Sender → receiver (receiver `--no-ack`) | Frames heard | With the Retry bit | Delivered from a Retry copy |
|---|---|---|---|
| 8733BU → 8822B | 21 492 | 20 114 | 1 |
| 8822B → 8733BU | 12 748 | 11 915 | 4 |

- With no ACK, each frame airs its whole chain and the receiver hears about
  16 Retry copies per unique frame.
- The 8822B's own CCX reports in that run: 16.44 airings per frame, max
  retries 16, and 912 of 945 frames written off at the limit. That
  confirms retry limit 16 is applied.
- **Control** (responder armed, 200 frames/s each way, MCS4, smoke run):
  - The 8822B heard 2 544 frames, 34 of them with Retry.
  - The 8733BU heard 2 339 frames, 41 of them with Retry.
  - So the bit tracks real retries and is not stuck on.
- **Counterpart**: one pair of four. The 8812CU and 8812EU are untested, and
  a die that never sets the bit would only show on its own pair.

**Cell 2 (saturated 1400 B unicast, pacer and in-flight bound off, responder armed): PASS on the kill lines for this pair.**

| Sender | MCS | Goodput (kbit/s) | §3 ceiling | Airings/frame (CCX) | Worst chain | Final rate = frame rate | In-flight max | Handover→delivery p50 / p99, whole run (ms) |
|---|---|---|---|---|---|---|---|---|
| 8733BU | 2 | 13 920 | ~14 200 | — (no CCX) | — | — | 24 | 13.5 / 17.2 |
| 8733BU | 3 | 17 153 | ~17 500 | — | — | — | 24 | 10.9 / 14.8 |
| 8733BU | 4 | 22 637 | ~22 700 | — | — | — | 22 | 8.3 / 11.9 |
| 8733BU | 5 | 26 765 | ~26 600 | — | — | — | 26 | 7.0 / 10.9 |
| 8822B | 2 | 13 665 | ~14 200 | 1.038 | 3 retries | yes (rate 14) | 155 | 123 / 132 |
| 8822B | 3 | 17 212 | ~17 500 | 1.032 | 5 retries | yes (15) | 155 | 98 / 114 |
| 8822B | 4 | 22 961 | ~22 700 | 1.022 | 4 retries | yes (16) | 158 | 73 / 85 |
| 8822B | 5 | 27 899 | ~26 600 | 1.020 | 2 retries | yes (17) | 158 | 62 / 72 |

- Goodput is measured at the sender from receipts. The receiver's own count
  agrees within 2.5 %.
- Loss: 0 with the 8733BU as sender. With the 8822B as sender, 0 at
  MCS4/5, and a computed 187 ‰ (MCS2) and 15 ‰ (MCS3). **Those two are not
  real loss.** The receiver's goodput equals the sender's, and there were 0
  CCX retry-drops. The cause is the next finding.
- Retry share: 0.1–0.2 % with the 8733BU sending to the 8822B; 1.8–3.4 %
  with the 8822B sending to the 8733BU, the weaker responder.
- **Kill lines**:
  - MCS2 delivers 13.9 / 13.7 Mbit/s, above 11.5. **MCS2 stays the floor.**
  - Worst chain on the 8822B sender is 5 retries (6 airings, about 4 ms at MCS3), under
    20 ms. **Retry 16 stays.**
  - **Not shown**: the 8733BU sender's worst chain (it has no CCX).
- Retries pinned at the frame's rate: every unicast frame's final rate is
  its own MCS. That is the first on-air proof for the 8822B die
  (ARCHITECTURE §11, cell 2). The ~10/s at rate 14 in the MCS3–5 runs are
  the MCS2 receipts; the Jaguar2 report does not flag them as BMC.
- **Counterpart**:
  - Near field, one pair, one channel, one unit each.
  - Saturated with both gates off: the latencies are queue latencies, not
    the design's operating point.
  - The receiver's 8822B logged 1–2 `LIBUSB_ERROR_PIPE` register reads per
    run while receiving about 2 000 frames/s. devourer's Jaguar2 DIG tick
    skipped once each time, with no frame loss.

**Finding A, for the operator: a deaf-ACK peer fills the chip queue past every bound the design has.**

- **What happened.** With the receiver hearing but not ACKing (cell 1's
  `--no-ack`), every frame takes the whole 17-airing chain (about 9.3 ms at
  MCS4), so the air drains about 108 frames/s.
- **8733BU.** It admits about 16 such frames. In-flight sat at a steady 16
  (under the bound of 32, so the bound never tripped), and handover to
  delivery was **150 ms** p50.
- **8822B.** It admits frames in 28 µs. The in-flight bound tripped, but
  every 500 ms write-off (21 in 15 s) let handover refill the chip. That
  gave an in-flight peak of 121 and **1.04 s p50 / 1.5 s p99** handover to
  delivery.
- **Why the bounds miss it.** The write-off assumes the outstanding frames
  are lost. Here they sit in the chip, and the chip cannot expire them
  (§5.2).
- **The same queue skews §8.**
  - With a chip queue longer than one receipt interval, the tail rule books
    queued frames as lost.
  - That is about 54 frames/s on the 8733BU in cell 1.
  - It is the 187 ‰ at MCS2 in cell 2.
  - The review also found that the write-off mark can hide real loss: late
    deliveries below `W` cancel losses above it.
- **Regime.** Cell 5 (deaf peer). It is only reachable when ACKs fail but
  receipts get through. Receipts go at MCS2 while ACKs go at legacy
  6 Mbit/s, so that is unusual, but an ACK collision regime could produce
  it.
- **Not changed.** The §9 rows "In-flight bound 32" and "In-flight
  write-off 500 ms" are left as they are, pending the operator.


### 2026-11-20 outage handling: operator ruling, simulation, and on-air smoke

- **Ruling** (operator, 2026-11-20): build the outage changes that a code
  review proposed. The review found finding A in the outage case: during a
  fade no receipt arrives, so the in-flight bound, checked only on receipt
  arrival, never tripped. The chip FIFO set the backlog, and the four chips
  stopped behaving alike (D10). The changes are in ARCHITECTURE §5.2, §5.3,
  §5.5, §6 and §9, and in WIRE §7, §8 and §9:
  - receipts every 25 ms;
  - the bound checked before every handover;
  - write-off driven by the receipts;
  - tail loss at four receipts (100 ms);
  - up-edge on `heard_ago` ≤ 1;
  - no step-down after a receipt gap;
  - outages never make capacity short;
  - flush on link-down.
- **Simulation**, not on air. A both-way blank at 714 frames/s, MCS4, with a
  chip FIFO of 16 frames (8733BU) or 121 (8822B), using the review's
  timeline model driving the real `Sender`/`Receiver`.

  The age of the first DATA delivered after the blank:

  | Blank | Before, FIFO 16 | Before, FIFO 121 | After, either FIFO |
  |---|---|---|---|
  | 100 ms | 86 ms | 86 ms | 86 ms |
  | 200 ms | 153 ms | 171 ms | 0.5 ms (first DATA at +9.7 ms) |
  | 500 ms | 135 ms | 426 ms | 0.5 ms |
  | 1000 ms | 138 ms | 852 ms | 0.5 ms |
  | 1500 ms | 0.5 ms (link went down) | 1107 ms | 0.5 ms |

  After the change, both FIFOs give identical numbers at every blank length.
  Blanks under about 200 ms still deliver frames that were queued before the
  blank, aged up to the blank's length. Those frames have not finished their
  retry chains. Only chip TX lifetime would bound that (ARCHITECTURE §5.2;
  not used yet).
- **On air**, RTL8733BU `0bda:f72b@1-1.2` ↔ RTL8812BU `0bda:b812@6-1`, ch36,
  `--txpwr-qdb -40`. Logs are in `bench/logs/2026-11-20-smoke-outage-gate*`.
  - **500 frames/s both ways** (`-2`): 0 lost, in-flight max 18 and 23, 40
    receipts/s.
  - **First run, before tail loss moved to four receipts** (no suffix): every
    interference burst booked 13 to 61 frames/s of "tail loss". The receiver
    showed those same frames delivered 40 to 65 ms late. That is why the tail
    age is 100 ms, as it effectively was with 100 ms receipts.
  - **714 frames/s one way, each direction** (`-cap-oneway`): exactly 714/s, in-flight
    max 4, 0 lost. The bound does not throttle a clear link at the cap.
  - **714 frames/s both ways at once** (`-cap`): 641 and 653/s handed over,
    in-flight max 30, p99 handover→delivery about 85 ms. With the bound off
    (`-cap-nogate`), run right after: 283 and 361/s, in-flight up to 187, p99
    139 and 593 ms.
- **Counterpart**:
  - These were sequential runs on a shared channel whose busyness changed
    between them. The bound-on/off pair is suggestive, not controlled.
  - No outage was made on air; outage behaviour is simulated.
  - Duplex at twice the cap is outside the design's operating point.

### 2026-11-20 RTL8733BU: data on the management queue vs the BE queue, and chip TX lifetime

- **Question.** The operator recalls that data goes on the management queue
  (QSEL 0x12) on the 8733BU as the workaround that made injection work.
  Chip TX lifetime only applies to the four AC queues, so the question
  matters for bounding stale frames in the chip.
- **Code and history.** devourer has sent every 8733B frame with QSEL 0x12
  on the first bulk-OUT endpoint since first light (`25cc15c`, 2026-08-10).
  The only stated reason is "QSEL_MGNT maps to HALMAC's HIGH DMA mapping"
  (`src/rtl8733b/Rtl8733bDevice.cpp` around line 604). No document, commit
  or test in the vendored copy or upstream (`~/dev/devourer` at `45f4022`)
  records an injection failure on another queue. **The recollection is
  neither confirmed nor refuted by the record.** The chip's queue map
  (`0x010c` = `0xf5a0`) sends BE to the LOW DMA, which is the third bulk-OUT
  endpoint.
- **Method.**
  - A throwaway patched devourer: `bench/patches/2026-11-20-8733b-qsel-lifetime-edca.diff`.
    It adds the env knobs `NOW_EXP_QSEL`, `NOW_EXP_EP`, `NOW_EXP_LIFETIME_US`
    (0x0426 bits 0–3, 0x04C0 in 256 µs units) and `NOW_EXP_EDCA_BE` (0x0508).
    The repo's `third_party/` is untouched.
  - The 8733BU `0bda:f72b@1-1.2` sends 500 frames/s at MCS4, 1400 B, with
    the in-flight bound on, for 10 s.
  - The RTL8812BU `0bda:b812@6-1` sends receipts only, as the stock build;
    `--no-ack` means it never ACKs.
  - Channel 36, `--txpwr-qdb -40`. Logs and `run.sh` are in
    `bench/logs/2026-11-20-8733bu-qsel/`.
  - Runs 1 and 6 were invalid: an empty env var parsed as QSEL 0. They are
    kept in `invalid/` and excluded here.

| Run | Queue / endpoint | Peer ACKs | Lifetime | Handed over (sender, middle 8 s) | Delivered (receiver, whole run) | Airings heard/s | Handover→delivery p50 / p99 |
|---|---|---|---|---|---|---|---|
| 9 | MGQ / EP0 (stock) | yes | — | 4000 | 4999, 0 lost | — | 0.78 ms / 4 ms |
| 2 | BE / EP2 | yes | — | 4000 | 4998, 0 lost | — | 0.93 ms / 4 ms |
| 3 | BE / EP0 | yes | — | 4000 | 4998, 0 lost | — | 0.94 ms / 4 ms |
| 7 | MGQ / EP0 | no | — | 861 | 1081 | ~1 870 | 147 ms / 157 ms |
| 8 | MGQ / EP0 | no | 30 ms | 862 | 1081 | ~1 875 | 147 ms / 153 ms |
| 4 | BE / EP2 | no | — | 116 (34 sends hit the 100 ms timeout) | 104 | ~180 | 1.46 s / 1.70 s |
| 11 | BE / EP2, CWmax pinned to 15 | no | — | 173 | 215 | ~385 | 0.69 s / 0.84 s |
| 5 | BE / EP2 | no | 30 ms | 3932 | 2757 | ~415 | 30.2 ms / 33 ms |

- **Findings.**
  1. **Injection on the BE queue works on a healthy link.** It delivered
     4000 of 4000 with ACKs, on its own endpoint or on EP0, with latency
     0.15 ms above MGQ. No failure to inject was reproduced.
  2. **Lifetime works on BE and not on MGQ.** On BE a 30 ms lifetime
     bounded p99 to 33 ms, against 1.70 s without it. On MGQ the same
     setting changed nothing (run 8 against run 7). This confirms that
     lifetime needs an AC queue.
  3. **The cost is retry speed.** With a peer that never ACKs, BE airs about
     180 retries/s, against about 1 870/s on MGQ, so one failing frame holds
     the queue about 10× longer.
     - The default BE EDCA is `0x005EA42B` (AIFS 0x2B, CW 15 to 1023).
       Pinning CWmax to 15 only doubled the rate.
     - About 2.8 ms per airing fits a 1400-byte frame at 6 Mbit/s. **Retries
       on BE may be falling back in rate despite DISDATAFB.** Unverified:
       nothing here logs per-frame rate.
     - If true, this breaks ARCHITECTURE §5.2's "17 airings, about 10 ms"
       for any frame on an AC queue.
  4. **The chip's lifetime-drop counter (`0x04EC` [31:16]) read 0
     throughout**, even while frames expired. It cannot be used as a signal.
- **Counterpart.**
  - One unit, near field, 10 s runs, sequential on a shared channel.
  - The BE rate-fallback cause is inferred, not shown.
  - Only the 8733BU was tested. The 8812BU (QSEL via `DEVOURER_TX_QSEL`)
    and the 8812CU/EU (BE already, with ≥ 3 endpoints) are untested.
- **Not changed.** ARCHITECTURE §5.2 still says lifetime is not used. Using
  it means moving data to an AC queue on the 8733B and 8822B, and finding 3
  must be explained or fixed first.

### 2026-11-20 why BE-queue retries are slow, and the fix (RTL8733BU and RTL8812BU)

- **Follows the entry above.** That entry suspected rate fallback. It is
  **ruled out**: the receiver's new per-airing rate histogram (`rx.rates` /
  `rx.rates_retry` in `now_bench`) shows every first airing and every Retry
  copy at rate code 16 (MCS4) on both queues (runs 12 and 13).
- **The record behind the operator's recollection exists, but upstream
  only.** devourer master's `src/rtl8733b/CLAUDE.md` (added in `3d92c86`,
  2026-11-09, after our `182e344`) records that without ACKs the 8733B's
  data queues are paced by the EDCA TXOP limit: BE about 310 frames/s, VO
  about 600, and the management queue about 2600. That makes the management
  queue the queue on which fast injection works. Zeroing BE's TXOP took BE
  to 1446/s. Upstream already zeroes it, but only inside `SetAmpduMode`.
- **Method.**
  - The receiver logs the host time of every copy it hears (scratch patch
    `NOW_EXP_DUMP`).
  - `gaps.py` reports the per-frame chain (first to last copy) and the
    median gap at each retry index.
  - Sender at 500/s, MCS4, 1400 B; the receiver never ACKs (`--no-ack`).
  - The 8812BU's queue and registers are set through devourer's own
    `debug.tx_qsel` and `debug.replay_wseq`, wired from env in the scratch
    `radio.cpp`. Patch: `bench/patches/2026-11-20-8733b-qsel-lifetime-edca.diff`.
    Logs: `bench/logs/2026-11-20-8733bu-qsel/`.
  - The 8733BU batches received frames to the host, so its per-index gaps
    are blurred. Its chain lengths hold.

| Run | Sender | Queue | BE EDCA (0x0508) | Lifetime | Chain p50 | Retry gap p50 |
|---|---|---|---|---|---|---|
| 15 | 8733BU | MGQ | — | — | 8.4 ms | 512 µs, constant |
| 14 | 8733BU | BE | default `0x005EA42B` (TXOP 3.0 ms, CW 15–1023) | — | 95.8 ms | ~3.0 ms for retries 1–5, then ~8 ms |
| 17 | 8733BU | BE | `0x0000A42B` (TXOP 0) | — | 64.4 ms | 0.6 ms, then doubling to ~5 ms |
| 16 | 8733BU | BE | `0x0000442B` (TXOP 0, CWmax = CWmin = 15) | — | **9.3 ms** | 576 µs, constant |
| 20 | 8812BU | MGQ | — | — | 8.4 ms | — |
| 21 | 8812BU | BE | default `0x0000A42B` (TXOP already 0) | — | 63.8 ms | — |
| 22 | 8812BU | BE | `0x0000442B` | — | **9.4 ms** | — |

- **The cause is two things, and both are needed.**
  - On the 8733B, BE holds each launch for TXOP 0x5E × 32 µs = 3.0 ms,
    retries included.
  - On both chips, BE's contention window doubles on every retry up to
    1023 slots.
  - The management queue does neither: it retries back to back, 512 µs
    apart at MCS4.
  - TXOP 0 alone still leaves a 64 ms chain. With CWmax at 15 and the
    default TXOP, airings rose only to about 385/s (run 11).
- **The fix, end to end**: data on BE, BE EDCA `0x0000442B`, and AC
  lifetime 30 ms (0x0426 |= 0x0F, 0x04C0 = 0x00750075).

| Run | Sender | Peer ACKs | Delivered at the receiver | Handover→delivery p50 / p99 |
|---|---|---|---|---|
| 9 | 8733BU MGQ (stock) | yes | 4999, 0 lost | 0.78 / 4 ms |
| 18 | 8733BU fix | yes | 4999, 0 lost | 0.97 / 4 ms |
| 7 | 8733BU MGQ (stock) | no | 1081 | 147 / 157 ms |
| 19 | 8733BU fix | no | 4774 | 29.1 / 30 ms |
| 25 | 8812BU MGQ (stock) | yes | 4986 (4000/4000 sender-side), 1.002 airings/frame | 1.48 ms p50 |
| 24 | 8812BU fix | yes | 4986 (3999/4000 sender-side), 1.004 airings/frame, final rate MCS4 | 1.67 ms p50 |
| 23 | 8812BU fix | no | 4824 | 29.5 / 31 ms |

- **What it changes.**
  - The healthy link costs 0.2 ms at p50.
  - With a peer that hears but never ACKs (finding A's regime), the
    lifetime cuts each dead chain at 30 ms. Newer frames get their first
    airing, which the peer hears, so video flows near the offered rate at a
    30 ms bound instead of 147 ms (8733BU) or about 1 s (8812BU,
    `docs/BENCH.md` finding A).
  - Both chips now give the same numbers (D10).
- **Defaults observed on the 8812BU:** 0x0426 = 0x10 (bit 4 only), 0x04C0 =
  `0x10001000`, 0x0508 = `0x0000A42B`.
- **Counterpart.**
  - One unit of each, near field, 10 s runs, a shared channel.
  - The 8812CU and 8812EU are untested. devourer already puts their data on
    BE when an adapter has 3 or more bulk-OUT endpoints
    (`jaguar3/TxQueueMap.h`), so **they may already have the slow BE retry
    chains today**. That is their cell 1/2 question.
  - A CWmax of 15 gives up exponential backoff, as the management queue
    already does. Against other stations on the channel it is less polite
    than stock BE.
  - The lifetime also cuts chains of frames that a live but weak peer would
    eventually have ACKed. With the 60 ms video deadline that is intended,
    but it is a change of contract.
- **Upstream (devourer), proposed, not filed.** These would be opt-in
  `DeviceConfig` knobs, each with the stock behaviour as default:
  - data on an AC queue without A-MPDU (master already has the 8733B
    plumbing, `TxDescConfig::qsel` and `ep_for_qsel`);
  - a BE EDCA override, or a "fast retry" flag that sets TXOP 0 and
    CWmax = CWmin;
  - an AC packet lifetime in µs.

  The case for upstream is this table. It needs a waybeam-now devourer bump
  (62 commits) to consume.

### 2026-11-20 devourer fork trial: the BE fix as real `DeviceConfig` knobs

- **What.** The fix from the entry above, built into devourer as three
  opt-in `DeviceConfig::Tx` knobs, default off:
  - `data_on_be`
  - `be_fast_retry`
  - `ac_lifetime_us`

  It is on the snokvist fork, branch `feature/ac-queue-fast-retry` at
  `23cf1c5`, on upstream `3855c89`. Not proposed upstream yet: the 8812CU
  and 8812EU come first.
- **Method.** `now_bench` was built against that worktree
  (`-DNOW_DEVOURER_DIR`), with env mapped onto the three fields in a scratch
  `radio.cpp`. Each run: 500 frames/s, MCS4, 10 s, ch36, −40 qdB, and a
  receiver logging every copy. Logs and `trial.sh` are in
  `bench/logs/2026-11-20-devourer-fork-trial/`.

| Sender | Knobs | Peer ACKs | Chain p50 | Delivered | Handover→delivery p50 / p99 max |
|---|---|---|---|---|---|
| 8733BU | none | no | 8.4 ms | 1074 | 147 / 165 ms |
| 8733BU | all three, 30 ms | no | 9.2 ms | 4863 | 29.4 / 30.8 ms |
| 8733BU | all three, 30 ms | yes | — | 4998 | 0.97 / 3.8 ms |
| 8812BU | none | no | 8.4 ms | 1114 | 279 / 295 ms |
| 8812BU | all three, 30 ms | no | 9.2 ms | 4868 | 29.8 / 31.3 ms |
| 8812BU | all three, 30 ms | yes | — | 4986 | 1.66 / 4.1 ms |

- **Every Retry copy is at MCS4** (rate code 16), in every run.
- **The stock 8812BU's 279 ms is PR #3's in-flight bound at work:** 32
  frames × 8.4 ms. Before that bound it was about 1 s (finding A).
- **Counterpart:**
  - one unit of each chip, near field, single 10 s runs;
  - the 8812CU and 8812EU are not run;
  - the knobs are not yet consumed by waybeam-now itself, only by a scratch
    build.
- **After the upstream-readiness review** (fork at `4e3b65b`, pushed to
  `snokvist/devourer` `feature/ac-queue-fast-retry`, no PR opened):
  - **What the review fixed:**
    - a batched URB can no longer mix DATA and MGMT frames;
    - on Jaguar2, DATA on BE now leaves on BE's own endpoint;
    - Jaguar3 applies the settings inside its bring-up write batch;
    - Jaguar2 applies them under its register lock;
    - the apply follows the `AckResponder.h` house shape.
  - **usbmon on the RTL8812BU** (3 s each): stock sends 1079 transfers on
    EP 0x05 (HIGH/MGMT); `data_on_be` sends 1079 on EP 0x08 (LOW/BE).
  - **Re-trial on the RTL8812BU:**
    - peer not ACKing: 9.2 ms chains, 4844 delivered, p99 31.2 ms;
    - healthy: p50 1.66 ms, 0 lost;
    - `data_on_be` alone, healthy: p50 1.67 ms.

### 2026-11-20 rate loop on air: RTL8812BU ↔ RTL8733BU

`now_bench --loop` (ARCHITECTURE §5.3, `include/now/rate.h`), one unit of
each chip on .242, near field, ch36, −40 qdB, 500 frames/s of 1400 B, single
10 s runs. Raw logs and the script: `bench/logs/2026-11-20-rate-loop/`
(`loop.sh <tag> <733|812> <home> [noack]`).

| Sender | Home | Peer ACKs | MCS each second | Trial copies | Rate changes | Troubles | Sent / receiver delivered | Lost (sender's count) |
|---|---|---|---|---|---|---|---|---|
| 8812BU | MCS4 | yes | 4 × 10 | 48, all in second 1 | 2 | 0 | 4986 / 4986 | 0 |
| 8733BU | MCS5 | yes | 5 × 10 | 72, all in second 1 | 3 | 0 | 4998 / 4998 | 0 |
| 8812BU | MCS4 | no (`--no-ack`) | 2 × 10 | 1 | 0 | 275 | 719 / 719 | 702 |

- **Healthy: floor to home in under a second, one step per three batches,**
  and no trials once at home. The 8812BU receiver saw the 8733BU's frames
  at MCS2/3/4 (about 175 each, the climb) and 4543 at MCS5.
- **Deaf peer: the loop holds the floor and never trials.** Every 17-airing
  chain makes the sender book loss, so every clean receipt is a trouble.
  That is the right action: the rate is not the problem.
- **The deaf run's "lost 702" is the tail rule, not the loop.** The
  receiver delivered all 719. Each frame waits behind up to 32 full chains
  (about 480 ms at MCS2), past the 100 ms tail age, so WIRE §8 books it lost
  before it lands. The chip-side AC lifetime (the devourer fork knobs, not
  adopted) would turn that delay into real loss at 30 ms.
- **Counterpart:**
  - the trouble path on air was seen only with a deaf peer; a marginal link
    (retry share over 20 %, scattered loss) needs the attenuator of cell 6;
  - no receipt gaps or outages were provoked on air; those rules are
    covered only by `tests/rate_test.cpp`;
  - one run per row; the 8812CU/EU are not run.

### 2026-11-20 `now_link` on air: socket to socket, and a receiver outage

The link program end to end: `tools/dgram_app.py` sends into the sender's
`--video-in` / `--control-in` sockets and reads the receiver's `--video-out`
/ `--control-out`. One unit of each chip on .242, near field, ch36, −40 qdB,
single runs. Video 500 datagrams/s × 1400 B for 10 s, control 10/s × 100 B.
Latency is app-to-app on one host. Raw logs and scripts:
`bench/logs/2026-11-20-now-link/` (`run.sh`, `outage.sh`).

| Run | Sender → receiver | Video in / out | Control in / out | App latency p50 / p99 / max |
|---|---|---|---|---|
| k1 | 8812BU → 8733BU, home MCS4 | 5000 / 5000 | 100 / 100 | 1.54 / 3.77 / 4.8 ms |
| k2 | 8733BU → 8812BU, home MCS5 | 5000 / 5000 | 100 / 100 | 0.75 / 3.3 / 5.5 ms |

Neither run had an expiry, an overflow, a failed send, or an absent or full
reader. Both are in order with no duplicates delivered.

**Outage (o2, 8812BU → 8733BU, video only, 13 s).** The receiving
`now_link` is stopped about 4 s into the video and restarted about 2 s later
with a new epoch.

- Within a second of the cut, handover stops at 32 frames in flight and the
  loop is at the floor (300 ms without a receipt). The link goes down a
  second later.
- While down, the arriving video is counted `expired` (2191). On restart
  the link comes up and is back at MCS4 within a second.
- The app received 4288 of 6500. Its worst latency over the run is 5.1 ms,
  so not one stale datagram was delivered after the outage.
- **Fixed in this change (run o1):** the first outage run counted 244
  `overflow` (the queue then dropped its oldest when full). While handover
  is stopped nothing popped, so expired entries piled up to the 128 bound.
  Expiry now also runs before every push. Since then a full queue no longer
  drops at all: it holds its stream (operator, 2026-11-20, D5 clarified).

**Counterpart:**
- one run each, one unit of each chip, both ends on one host;
- `now_link` and the apps ran as root (the sockets are created with the
  default mode), and `net.unix.max_dgram_qlen` was the host default;
- the 8812CU/EU are not run;
- cell 5 (dead, deaf and intermittent peer with control the other way) is
  only partly covered by the outage run.

**After the review and the hold change** (`1813cb9`, same rig, 8812BU →
8733BU):

| Run | Offered video | Result |
|---|---|---|
| k3 | 500/s | 5000 / 5000 video, 100 / 100 control; app latency 1.53 / 3.68 / 4.8 ms |
| o3 | 500/s, receiver outage | 4291 delivered of 6500; 2181 expired; never held; back at MCS4 within a second; worst latency 4.7 ms |
| k4 | 3000/s (over what the air carries) | see below |

**k4, overload: the hold works, and it shows its cost.**
- The app's blocking sends were held to 21 285 in 10 s against the 30 000
  it asked for.
- The link sent 1270 video datagrams a second at MCS4. All 12 717 were
  delivered, with 0 lost.
- The video queue sat at its 60 ms deadline, with 8568 expired and 9019
  holds.
- Control was unharmed: 100 / 100, p50 4.2 ms.
- **Counterpart:** delivered video was 89 ms old at p50 (p99 107 ms),
  against a `queue_ms` of 60. The rest waited in the kernel socket queue
  (this host's `max_dgram_qlen` is 512) and in the chip. As ARCHITECTURE §7
  now says, that wait is not counted in the deadline or in `queue_ms`.

**After `now::Link`** (`d20e699`, the review's refactor: `now_link` and
`now_bench` both drive one core class). Regression on the same rig,
8812BU → 8733BU, one run each. Logs: `bench/logs/2026-11-20-rate-loop/r1-*`,
`bench/logs/2026-11-20-link-refactor/`, `bench/logs/2026-11-20-now-link/k5-*`.

| Run | Before | After |
|---|---|---|
| `now_bench --loop`, home MCS4, 500/s | MCS4 within 1 s, 0 lost | MCS4 within 1 s, 4975 / 4975, 0 lost |
| `now_bench`, saturated, fixed MCS2, gates off (cell 2 shape) | 13.9 Mbit/s | 14.0 Mbit/s |
| `now_link` socket to socket, 500/s + control | 5000 / 5000, p50 1.53 ms | 5000 / 5000, 100 / 100, p50 1.52 ms |

### 2026-11-20 the capacity statement on air, through a receiver outage

`now_link --statement-out` on the sender, read by `tools/dgram_app.py stmt`.
Same rig and outage as `outage.sh`: the receiving end is stopped about 4 s
into 500 datagrams/s of video and restarted about 2 s later.
Script: `bench/logs/2026-11-20-now-link/statement.sh`.

- **s1 (`46295f7`) found a spec violation.** In the second between the
  receiver going silent and the link going down, the statement went
  **short**: capacity read 8000 → 2662 → 415 before 0. Every short
  condition held: the link was up, the loop was at the floor after 300 ms
  without a receipt, and the video queue was backed up behind the
  in-flight bound. ARCHITECTURE §6 says receipt silence must not count. An
  adaptor would have cut the encoder for an outage, which is the case this
  link exists to ride through.
- **s2 (fixed):** a backlog counts only while receipts are fresh. The
  statement reads 8000, then 0 while down, then 8000 again; it is never
  short. `queue_ms` (60) and `expired` (to 2180) still show the outage
  while it lasts. 162 statements in 16.1 s, the 100 ms interval. The app
  received 4289 of 6500, worst latency 4.8 ms.
- **s3 (the short state dropped, operator 2026-11-20):** the capacity is
  the cap while up and 0 while down. 8000, then 0 while down, then 8000
  again; `queue_ms` 60 and `expired` rising to 2181 show the outage. 162
  statements in 16.1 s. The app received 4291 of 6500, worst latency 4.8 ms.
  The s1 failure cannot recur: nothing lowers the figure while the link is up.
- **Counterpart:**
  - a link too weak to carry the cap at the floor was not produced on air
    (cell 6's attenuator); `tests/link_test.cpp` covers it on a lossy,
    rate-limited simulated air: the statement stays at the cap while video
    backs up and expires;
  - one run each, one host.

### 2026-11-20 abstract socket names, waybeam_venc's addressing

`now_link --video-in @venc-video` (an abstract name, as waybeam_venc's
`outgoing.server=unix://venc-video` sends to) and `--video-out
@now-rx-video`, driven by `tools/dgram_app.py` with 1412-byte datagrams (a
1400-byte RTP payload plus its 12-byte header), 500/s for 10 s, 8812BU →
8733BU, ch36, −40 qdB. Logs: `bench/logs/2026-11-20-abstract/`.

- 5000 / 5000 delivered, in order; p50 1.53 ms, p99 3.81 ms, max 4.8 ms
  app to app. MCS 2 → 3 → 4 within 2 s, 0 lost, nothing `bad`
  (oversize) or held.
- Counterpart: a stand-in for waybeam_venc, not waybeam_venc itself (that
  is cell 4, on the SSC338Q); `tests/sockets_test.cpp` sends to the name
  exactly as venc's `output_socket.c` builds the address. One run.

### 2026-11-20 UDP output, as waybeam-hub's RTP input is fed

The receiving `now_link --video-out udp://127.0.0.1:5600` (D12 as ruled
2026-11-20); the sender's `--video-in @venc-video`; `tools/dgram_app.py`
sending 1412-byte datagrams at 500/s for 10 s and receiving on UDP 5600.
8812BU → 8733BU, ch36, −40 qdB. Logs: `bench/logs/2026-11-20-udp-out/`.

- 5000 / 5000 delivered, in order; p50 1.53 ms, p99 3.87 ms, max 4.8 ms
  app to app. MCS4 within 2 s, 0 lost. Output counters: 0 full, 0 errors.
- A malformed output (`udp://localhost:5600`: names are not resolved) is
  refused at startup, before the adapter is claimed.
- Counterpart: a stand-in reader, not waybeam-hub. UDP cannot tell an
  absent reader, so `out.absent` stays 0 on a UDP output whether or not
  anything listens. One run.

### 2026-11-20 cells 1 and 2 and `now_link`: RTL8812EU ↔ RTL8812BU (both directions)

RTL8812EU `0bda:a81a@1-1` (devourer: RTL8822E) and RTL8812BU
`0bda:b812@6-1`, ch36, this host. The 8812EU is the adapter the SSC338Q
camera board will carry. Power: the 8812BU at −40 qdB; the 8812EU at −40,
then at −48 (its floor) from the cell 1 control onward. Even at −48 the
8812BU hears it at −17 to −19 dBm, which is near-field compression
territory. The 8812EU hears the 8812BU at about −42 dBm. Logs:
`bench/logs/2026-11-20-cell1-8812eu-8812bu/`,
`bench/logs/2026-11-20-cell2-8812eu-8812bu/`,
`bench/logs/2026-11-20-eu-now-link/`. Each cell was run once, 15 s per run.

- **Bring-up:** the 8812EU is up 4.75 s after opening (`j3init.total`), with
  the responder armed at the derived address.
- **Cell 1 (Retry bit): PASS, both ways.**
  - 8812EU → 8812BU, responder off: Retry set on 2514 of 2705 heard.
    Control (responder on): 200/s, 1800 delivered, 0 lost; send p50 70 µs,
    max 363 µs.
  - 8812BU → 8812EU, responder off: Retry set on 17388 of 18873. Control:
    2200 delivered, 0 lost.
  - With no ACK, the 8812EU's send call takes **30.6 ms p50 and 85 ms max**,
    against 9 ms on the 8733BU and 28 µs on the 8812BU, and it handed over
    14 frames/s against 105–110. That is retry exhaustion only: with ACKs
    the same send takes 70 µs.
- **Cell 2 (saturated 1400 B, pacer and in-flight bound off): PASS.** The
  8812EU sends with `--tx-report`. Every frame left at the rate it was set
  to (final rate codes 14–17 = MCS2–5) with no retry drops:

  | MCS | 8812EU sent | 8812BU received | airings/frame | send p50 / max |
  |---|---|---|---|---|
  | 2 | 13 919 kbit/s | 13 880 | 1.039 | 710 µs / 6.9 ms (steady) |
  | 3 | 17 392 | 17 413 | 1.042 | 562 µs / 9.8 ms |
  | 4 | 23 383 | 23 409 | 1.053 | 413 µs / 8.0 ms |
  | 5 | 28 351 | 28 352 | 1.049 | 342 µs / 7.8 ms |

  The other way, with the 8812EU receiving: 13 060 kbit/s at MCS2 and
  25 681 at MCS5, both equal to what the 8812BU sent, 0 receive-queue drops.

  Counterparts:
  - MCS2 computed 349 ‰ "lost". As on the first pair (the 8812BU's 187 ‰),
    that is about 155 frames queued in the chip with the bound off; the
    receiver's goodput equals the sender's.
  - The MCS2 run's last 2 s are excluded. The 8812BU, quicker to start,
    finished first, and the 8812EU then sent to nobody: 14 USB timeouts
    (`bulk_send EP 8 FAIL rc=-7`) and an 80 ms send. With the receiver
    kept 5 s longer (MCS3–5) there were none.
  - A failed receipt send is not counted anywhere (`now_bench` and
    `now_link` ignore its result).
- **`now_link`, venc-style at the cap:** `@venc-video` in,
  `udp://127.0.0.1:5600` out, 1412 B at 700/s (7.9 Mbit/s) for 15 s, rate
  loop on (home 4). Every run climbed to MCS4, lost 0, and its statement
  stayed at 8000.

  | Sender | delivered | p50 | p99 | max | in-flight per-second samples | expired |
  |---|---|---|---|---|---|---|
  | 8812EU (run 1) | 10482 / 10500 | 1.15 ms | 30.8 ms | 64.9 ms | steady 16; **32** in seconds 12–13 | 18 |
  | 8812EU (run 2) | 10500 / 10500 | 1.04 ms | 21.5 ms | 35.9 ms | steady 15; **32** in second 11 | 0 |
  | 8812BU | 10500 / 10500 | 1.52 ms | 5.24 ms | 11.2 ms | steady 16; 29 once | 0 |

  **Finding: at the cap, the in-flight bound of 32 trips on one late
  receipt.**
  - At 700 frames/s and a receipt every 25 ms, about 17 frames are always
    awaiting a receipt. One receipt late or lost makes about 35, so
    handover stops until the next one arrives.
  - The queue then backs up (17 ms in run 2, 16 ms and 18 expired in
    run 1), and the stall is the latency tail.
  - This meets the ARCHITECTURE §9 kill line for "In-flight bound" ("Cell 3:
    handover stopping below the cap with a live peer"), and contradicts §5.3
    "one lost receipt costs nothing" at the cap.
  - It tripped in both 8812EU-sending runs. The 8812BU-sending run came
    within 3 frames.
  - Not yet known: whether the 8812EU misses or delays the 8812BU's
    receipts more often (while it sends, it receives on the same USB link).
    `now_link` logs only per-second samples of in-flight, not its maximum or
    the gap between receipts.
  - The §9 row and WIRE §8 are left as they are pending the operator's
    ruling.
  - Counterpart: 500/s on the 8733BU ↔ 8812BU pair never came near the
    bound (about 13 frames per interval).

### 2026-11-20 devourer fork trial on the RTL8812EU (Jaguar3)

The fork's three knobs (`data_on_be`, `be_fast_retry`, `ac_lifetime_us` =
30 ms; snokvist/devourer `feature/ac-queue-fast-retry` at `4e3b65b`) on the
RTL8812EU `0bda:a81a@1-1` as sender at −48 qdB, 500/s, MCS4, 1400 B, 10 s.
The RTL8812BU `0bda:b812@6-1` receives and logs every copy. Method and
summary: `trial-eu.sh`, the 8812EU variant of the entry above's `trial.sh`.
Logs: `bench/logs/2026-11-20-devourer-fork-trial/e1`–`e4`.

| 8812EU sender | Peer ACKs | Chain p50 | Handover→delivery p50 / p99 max |
|---|---|---|---|
| stock | no | 64.8 ms | **3748 / 7078 ms** |
| all three, 30 ms | no | 9.2 ms | **29.4 / 30.9 ms** |
| all three, 30 ms | yes | — | 0.97 / 4.8 ms |
| stock | yes | — | 0.96 / 4.3 ms |

- **The stock 8812EU has the slow BE retry chains** that the 8733BU and
  8812BU entry predicted for Jaguar3 (64.8 ms). With a peer that hears but
  never ACKs, it delivers video **3.7 s old at p50**. The in-flight bound of
  32 limits frames, not age: 32 frames × tens of ms, behind a chip queue.
- **With the knobs, the chip's lifetime cuts every dead chain at 30 ms**, as
  on the 8733BU and the 8812BU. A healthy link costs nothing measurable.
- **The send call no longer blocks on a dead peer.** The sender's `send_us`,
  peer not ACKing: stock 53.4 ms p50 and 101 ms max; with the knobs 63 µs
  p50 and 236 µs max. Healthy with the knobs: 54 µs p50.
- Every Retry copy is at MCS4 (rate code 16).
- Counterpart: one unit, near field, single 10 s runs. The 8812CU is still
  not run.

### 2026-11-20 receipt loss and the in-flight bound at the cap (RTL8812EU ↔ RTL8812BU)

`now_link` with the receipt counters (`feature/receipt-stats`, `4518a90`):
700 × 1412 B/s for 25 s, `@venc-video` in, `udp://127.0.0.1:5600` out,
rate loop on, ch36. Logs: `bench/logs/2026-11-20-eu-receipts/`.

| Video sender | Receipts it missed from the peer | Peer missed of its receipts | Bound stalls | App p99 / max |
|---|---|---|---|---|
| 8812EU | 100 of 1263 (7.9 %), all 50 ms gaps | 14 (1.2 %) | 47 | 6.0 / 17 ms |
| 8812BU | 41 (3.5 %) | 82 (6.5 %) | 37 | 4.9 / 12 ms |

- **Receipts are sent on time:** own send gaps peak at 25.0–27.9 ms; no
  receipt send failed.
- **They are lost on the air:** group-addressed, one airing, no ACK. The
  8812EU misses 6.5–8 % of the 8812BU's receipts whichever end sends video.
  The 8812BU misses 1.2–3.5 % of the 8812EU's. Cause unknown.
- **Every lost receipt at the cap trips the in-flight bound of 32** (steady
  15–21). Handover stops until the next receipt, while every video frame had
  been delivered: 17 500 / 17 500 both runs, 0 expired.
- With the entry above, this is the case against the bound: it stalls a
  healthy link on a lost receipt and does not bound age on a dead one
  (279 ms 8812BU, 3.7 s 8812EU).

### 2026-11-20 cells 1 and 2 and the devourer fork trial: RTL8812CU ↔ RTL8812BU

RTL8812CU `0bda:c812@1-1` (devourer: RTL8822C, up 5.2 s after open) and
RTL8812BU `0bda:b812@6-1`. Both at −40 qdB: nothing below −40 moves the
8812CU. ch36, single 15 s runs, near field; RSSI −44 to −50 dBm both ways.
Logs: `bench/logs/2026-11-20-cell1-8812cu-8812bu/`,
`bench/logs/2026-11-20-cell2-8812cu-8812bu/`, and
`bench/logs/2026-11-20-devourer-fork-trial/c1`–`c4` (`trial-cu.sh`).

- **Cell 1 (Retry bit): PASS, both ways.**
  - 8812CU → 8812BU, responder off: Retry set on 3084 of 3314. Control:
    2800 delivered, 0 lost, send p50 64 µs.
  - 8812BU → 8812CU, responder off: 18397 of 20015. Control: 2600
    delivered, 0 lost, though 330 of 3069 frames needed a retry (the
    8812CU's responder, as devourer records: 69 % single shot).
  - With no ACK the stock 8812CU blocks like the 8812EU: send p50 31 ms,
    max 110 ms. 190 USB timeouts on its own receipts (`EP 8`, 108 bytes).
- **Cell 2 (saturated 1400 B, the 8812CU sending with `--tx-report`): PASS.**
  Every frame left at its set rate, with no retry drops:

  | MCS | sent | received | airings/frame | send p50 / max |
  |---|---|---|---|---|
  | 2 | 12 974 kbit/s | 12 874 | 1.050 | 710 µs / 8.8 ms |
  | 3 | 16 576 | 16 516 | 1.034 | 562 µs / 14.3 ms |
  | 4 | 23 737 | 23 085 | 1.039 | 413 µs / 16.2 ms |
  | 5 | 26 123 | 26 250 | 1.155 | 342 µs / 34.4 ms |

  MCS2 and MCS3 are about 0.9 Mbit/s below the other three chips (13.9,
  17.4), still above the 11.5 kill line. The 8812CU as a saturated receiver
  was not run.
- **Fork trial** (`data_on_be`, `be_fast_retry`, `ac_lifetime_us` = 30 ms,
  fork `4e3b65b`; 500/s, MCS4, 10 s):

  | 8812CU sender | Peer ACKs | Chain p50 | Delivered age p50 / p99 max | Send p50 / max |
  |---|---|---|---|---|
  | stock | no | 72.9 ms | **3313 / 6635 ms** | 62.7 / 99.9 ms (90 USB timeouts) |
  | all three | no | 10.4 ms | **29.4 / 30.9 ms** | 57 / 394 µs |
  | all three | yes | — | 0.96 / 4.5 ms | 63 / 196 µs |
  | stock | yes | — | 0.96 / 4.2 ms | 57 / 1072 µs |

- **With this, the knobs are measured on all four chips**:
  - delivered age with a dead peer is held at the lifetime;
  - the send call no longer blocks;
  - a healthy link is unchanged.

  This is ARCHITECTURE check 1 (redesign) done.
- **Counterpart:** one unit, near field, single runs. Every Retry copy is at
  MCS4.

### 2026-11-20 the redesign on air: checks 2–4 and a retry-limit comparison

`feature/redesign` (`docs/ARCHITECTURE.md` D20/D21):
- devourer fork knobs on, lifetime 20 ms, retry limit 7;
- no pacer, no in-flight bound, no rate loop;
- video at MCS4, host video deadline 20 ms.

RTL8812CU `0bda:c812@1-1` and RTL8812BU `0bda:b812@6-1`, both −40 qdB, ch36.
`now_link` with `@venc-video` in and `udp://127.0.0.1:5600` out, at 700 ×
1412 B/s. Logs: `bench/logs/2026-11-20-redesign-check2/`, `-check3/`,
`-check4/`, `-retry/`.

- **Check 2, the tail without the bound (25 s each way): PASS on latency.**

  | Video sender | delivered | p50 | p99 | max | receipts lost by the sender | queue_ms |
  |---|---|---|---|---|---|---|
  | 8812CU | 17497 / 17500 | 1.00 ms | 3.77 ms | 7.3 ms | 119 of ~1348, gap up to 75 ms | 0 throughout |
  | 8812BU | 17497 / 17500 | 1.70 ms | 4.66 ms | 13.2 ms | 36, gap up to 50 ms | 0 throughout |

  - Against the first design on the same traffic, p99 was 21–31 ms (8812EU)
    and 4.9–6.0 ms (8812BU), with 37–47 bound stalls per 25 s.
  - Receipt loss no longer touches latency.
  - Counterpart: **3 datagrams lost each way.** The first design with retry
    limit 16 lost 0 of 17 500, which motivated the comparison below.
- **Retry limit 7 against 16** (`now_bench`, 8812BU → 8812CU, 700/s, MCS4,
  25 s, `--tx-report`):

  | Retry limit | Sent | Delivered | Retry drops (tx.report) | Most retries used | Airings/frame | Latency p50 / p99 / max |
  |---|---|---|---|---|---|---|
  | 7 | 16701 | 16690 | **11** | 7 (at the limit) | 1.092 | 1.66 / 4.63 / 11.3 ms |
  | 16 | 16750 | 16750 | **0** | 9 | 1.065 | 1.66 / 4.56 / 8.0 ms |

  - At near field some frames need 9 retries. The sender is the 8812BU,
    retrying toward the 8812CU's ACK responder, which misses about 11 % of
    frames (cell 1).
  - A limit of 7 dropped 11, spread over 10 of the 25 seconds (one or two
    per second), and bought no latency.
  - Counterpart: the two runs saw slightly different air (1.092 against
    1.065 airings per frame). The logs keep only the largest retry count,
    not how many frames went past 7, so on the retry-16 run's air a limit
    of 7 might have dropped fewer than 11. Two 25 s runs at near field.
  - **Operator ruling, 2026-11-20: D21's retry limit is 16** (the chip
    lifetime, not the retry limit, now bounds age). The attenuator sweep
    is still to confirm it, judged on latency p99 as well as loss.
- **Check 3, freshness after an outage (8812CU sends): PASS.**
  - The receiving `now_link` was stopped about 4.5 s into the video and
    restarted, a peer restart.
  - The link went down within 1 s (statement 0) and the video was flushed:
    686 expired.
  - It came back up 1 s later. 12 617 / 14 000 delivered (the gap is the
    outage).
  - **No datagram delivered at any time was older than 6.3 ms**
    (p99 3.92 ms), against a budget of 20 + 20 ms.
  - Counterpart: one run, the 8812CU sending, retry limit 7. The log
    predates the fix below (`tx.lost` reads 3476); the fix is unit-tested,
    not yet rerun on air.
  - The run exposed a statistics bug, fixed in the same branch: after the
    restart the sender booked 3475 frames as "lost" (all those sent before
    the outage). A fresh receiver's `highest` starts at the first frame it
    hears, and the write-off mark that used to absorb this went with the
    bound. Loss now counts from the counter at the last link-up or peer
    restart (WIRE §8), and `sender_test` holds both cases.
  - Not run: a 100–300 ms RF blank (needs the attenuator).
- **Check 4, control without a pacer: PASS, narrowly.**
  - Video 700/s in 12-datagram bursts, control 50/s × 100 B, 20 s, the
    8812CU sending; control goes out on `udp://127.0.0.1:5601`.
  - Control: 998 / 1000, **p50 0.84, p99 8.28, max 9.9 ms** against the
    10 ms line.
  - Video: 14 004 / 14 004, p50 4.22, p99 10.16, max 13.5 ms. Inside a
    burst, later frames wait for the earlier ones; a 12-frame burst is about
    6 ms of air at MCS4.
  - Control is first in the host queue but shares the chip's BE queue with
    video, so it can wait behind one burst. RC goes ground to camera, where
    no video queues.
  - Counterpart: one run, at MCS4 only, 1.7 ms inside the line. At MCS2 a
    12-frame burst is about 9.5 ms of air, so a home rate of MCS2 or MCS3
    would likely fail this check.
  - The 2 control datagrams lost were with retry limit 7.

### 2026-11-20 the shipped settings on air: dead peer and check 3 rerun (RTL8812CU ↔ RTL8812BU)

`main` at `26a1119`: lifetime 20 ms, retry limit 16, MCS4, −40 qdB, ch36.
RTL8812CU `0bda:c812@1-1` and RTL8812BU `0bda:b812@6-1`. Logs:
`bench/logs/2026-11-20-shipped-deadpeer/` and
`bench/logs/2026-11-20-shipped-check3/` (`../2026-11-20-redesign-check3/check3.sh`).

- **Dead peer** (`now_bench`, 700/s for 15 s; the peer hears everything
  and never ACKs, `--no-ack`): **delivered age held at the 20 ms
  lifetime** on both chips.

  | Sender | Sent | Delivered (unACKed copies) | Age p50 / p99 / max | Send call p50 / p99 / max |
  |---|---|---|---|---|
  | 8812CU | 10505 | 10086 | 20.0 / 20.8 / 21.1 ms | 55 / 86 / 1505 µs |
  | 8812BU | 9696 | 9308 | 20.4 / 21.4 / 21.9 ms | 28 / 55 / 1033 µs |
  | 8733BU (`0bda:f72b@1-1.2`, to the 8812BU) | 10501 | 10066 | 20.0 / 20.9 / 21.7 ms | 61 / 388 / 2183 µs |

  - With a 30 ms lifetime and stock settings, the same chips gave 3.3 s
    (8812CU) and 279 ms (8812BU).
  - Counterpart: these runs use `now_bench`, not `now_link`, because the
    dead peer is `now_bench --no-ack`.
- **Check 3 rerun** (`now_link` both ends, 700 × 1412 B/s for 20 s; the
  receiving `now_link` is stopped about 4 s in and restarted 0.5 s later):
  **PASS both ways**.

  | Sender | Delivered | Age p50 / p99 / max | Flushed at link-down | Sender's `tx.lost` |
  |---|---|---|---|---|
  | 8812CU | 12622 / 14000 | 1.01 / 4.04 / 7.6 ms | 687 | 0 (was 3476 before the fix) |
  | 8812BU | 9764 / 14000 | 1.71 / 4.45 / 8.2 ms | 3553 | 0 |
  | 8733BU (to the 8812BU) | 12616 / 14000 | 1.02 / 3.94 / 6.2 ms | 688 | 0 |

  - The statistics fix holds on air.
  - **The 8812BU-sending run was down for 5 s after the restart, not 1 s.**
    The cause is the restarted 8812CU's own bring-up, not the link. As a
    receiver it printed its first second about 6 s after starting (the
    8812BU took about 2 s), and the link came up within its first second.
    A fade without a process restart does not pay this.
  - **Counterpart: loss the sender does not count.** In the 8812CU run,
    14000 − 12622 − 687 ≈ 690 frames went into the dead air in the second
    before link-down. They are neither delivered nor flushed, and the
    sender books them as nothing: a restarted peer's counters begin after
    them. This is review finding 4 (statistics only); the receiving
    application's count is the truth.
- **Check 2 with the 8733BU sending** (`now_link`, 700 × 1412 B/s, 25 s,
  to the 8812BU): **17500 / 17500 delivered, p50 1.02, p99 3.89, max 9.5
  ms**; 61 receipts lost, `queue_ms` 0 throughout, nothing expired.
- **Not run:** an RF blank and the attenuator (no attenuator here); the
  8812BU on a USB 2 port (it needs moving); the 8812EU as sender
  (unplugged). The 8812CU was unplugged for the 8733BU runs.

### 2026-11-20 cell 4, first run: now_link on the SSC338Q beside real waybeam_venc

- **Camera:** .232, SSC338Q, RTL8812EU `0bda:a81a` at default power.
- **Software:**
  - `now_link` cross-built from `main` (`26a1119`) with waybeam-p2p's `cmake/toolchain-ssc338q.cmake` (OpenIPC g++ 13.3) and waybeam-link's armv7 libusb; no code change;
  - venc `outgoing.server` set to `unix://now-video` (hub stopped; the config is backed up as `/etc/waybeam.json.pre-now-cell4-20261120`).
- **Ground:** this host, the RTL8733BU `0bda:f72b@1-1.2`, `--video-out udp://127.0.0.1:5600`.
- **Run:** 68 s, ch36, MCS4. Logs: `bench/logs/2026-11-20-cell4-ssc338q/`.

- **The cost on the SSC338Q is small: PASS.**
  - `now_link` used 6.6 % CPU, the same as venc, with the board 80 % idle.
  - That was at 1709 datagrams/s, 2.4 times the design rate.
  - (The board's load average of 14 is blocked kernel threads, present before the run.)
- **venc on .232 is set to 19 092 kbit/s CBR** (720p100, 6 slices), not the 8 Mbit/s cap: 1687–1726 datagrams/s.
- **The link held up as designed when overloaded:**
  - up all 68 s; `queue_ms` at most 3 ms;
  - 153 host overflows (all at the start), 0 deadline expiries;
  - 103 552 of 116 245 delivered (89.1 %);
  - **13 384 (11.5 %) expired in the chip**, the lifetime at work;
  - 176 receipts lost of about 2730.
- **RSSI −17 to −23 dBm** at default power: hot near field.
- **Counterpart: this is not the design point.**
  - At 19 Mbit/s the air is nearly saturated, so the 11.5 % says what happens over the cap, not at it.
  - Latency could not be measured: the two hosts' clocks are not synchronised, and venc's RTP carries no send stamp the tools read.
  - Still to run: venc at or under 8000 kbit/s.

### 2026-11-20 cell 4 at the design rate: venc 8000 kbit/s, lowest TX power at both ends

- **Setup:** as the first run, but venc `bitrate` 8000 (CBR, 720p100, 6 slices). Power at each chip's floor: the 8812EU at −48 qdB, the 8733BU at −96 qdB.
- **Run:** 63 s on the camera. Logs: `bench/logs/2026-11-20-cell4-ssc338q-8m/`. The .232 config is left this way for further testing (operator).

- **PASS.**
  - venc gave 746–762 datagrams/s; the link was up throughout.
  - `queue_ms` at most 1 ms; 0 overflow.
  - Deadline expiries: 273, all before link-up (flushed, §5.5), none after.
  - Lost by the receipts' count: 8 before t = 61 s (about 0.02 %).
  - Ground delivered 47 864 to `udp://127.0.0.1:5600`.
  - RSSI about −38 / −36 dBm.
  - `now_link` 6.3 % CPU, venc 3.1 %, the board 84 % idle.
- **Finding: the camera's statistics went wrong twice.**
  - **What happened:**
    - At t = 58 s, one accepted receipt carried a lower `retried`.
    - At t = 62 s, one carried `highest`, `unique` and `retried` all far lower, like a receiver that had just started.
    - The sender's unsigned deltas wrapped: `delivered`, `lost` and `retried` jumped by about 2³².
  - **No effect on delivery.** The receipt gates nothing (D20).
  - **Cause not established.** Candidates:
    - a frame misparsed on the 8812EU's receive path, which logged **468 `rx.parse_abort` in 60 s** (232 in the first run);
    - a second receiver on ch36 with link id 5742.
  - **Fix to make:** the sender must not judge a receipt whose cumulative counters go backwards within one epoch. It should count it apart (WIRE §8), so one bad receipt cannot poison the log.
- **Counterpart:**
  - one 60 s run, near field;
  - latency not measured: the hosts' clocks are not synchronised;
  - venc output is real but the scene was static.

### 2026-11-20 the cell 4 bad receipts: zero-copy USB RX on the SSC338Q
- **Setup:**
  - as the 8 Mbit/s cell 4 run above: camera .232 (RTL8812EU `0bda:a81a`) at −48 qdB, ground RTL8733BU `0bda:f72b@1-1.2` at −96 qdB, ch36;
  - venc at 8000 kbit/s.
- **Cause, found by the correctness review (its raw logs are in its scratch dir, recounted here):**
  - devourer's default zero-copy RX (`usb.rx_zerocopy`, usbfs DMA memory) hands up stale 64-byte aligned blocks behind a current header and a clean CRC bit;
  - a software FCS over every frame the chip called clean, A-B-A, same binary:

    | Zero-copy | Length | Software FCS bad | `rx.parse_abort` |
    |---|---|---|---|
    | on | 132 s | 275 of 160 000 | 161 |
    | off | 93 s | **0 of 140 000** | **0** |
    | on | 58 s | 81 of 60 000 | 37 |

  - the same buffer read twice in one callback differed in whole aligned 64-byte blocks;
  - the x86 ground had 0 bad of 248 966 frames, 0 aborts.
- **Why it mattered beyond the statistics:** both directions accept only a number above the last one seen until an epoch change (WIRE §7.6, §7.7). One corrupted frame carrying a high counter or receipt sequence would stop that direction until the far end restarts.
- **Fix (`fix/rx-host-corruption`):** zero-copy off, and the radio layer checks the FCS itself on the copy it keeps (`rx.fcs_host`, `rx.unverified`).
- **This branch on air** (logs `bench/logs/2026-11-20-rx-fcs-host/`, 120 s each, camera-side counts from the camera's NDJSON):

  | Arm | Zero-copy | `rx.fcs_host` | `rx.parse_abort` | Video sent / lost (receipts) | Ground video | Link down |
  |---|---|---|---|---|---|---|
  | 1 | on (old default) | 1 | 204 | 94 630 / 73 | 94 958 | never |
  | 2 | off (shipped) | 0 | 0 | 67 496 / 15 | 67 718 | never |

  - The first version of the check read the USB buffer, then copied it, and counted 0 in the same setup with 164 aborts. Checking the copy fixed it.
  - Arm 1's 1 catch is per frame addressed to this link (about 40 receipts/s); a corrupted address makes a frame foreign and it is dropped before the check.
- **Counterpart:**
  - arm 2 is the rerun after .232 rebooted (the first run's camera log was lost with `/tmp`). venc sent fewer datagrams after the reboot, 549/s against 769/s, so the loss counts are not like for like; the parse aborts and `rx.fcs_host` are the measure;
  - near field only;
  - waybeam-link on .232 uses the same devourer default and was not checked.

### 2026-11-21 the kernel cause: usbfs maps coherent memory cached (SSC338Q, 4.9.84)
- **Cause:** `usbdev_mmap()` in 4.9.84 maps `usb_alloc_coherent()` memory (uncached on the Cortex-A7) to userspace with `remap_pfn_range()` and cached attributes. Mainline fixed it in 2020 (2bef9aed6f0e, a0e710a7def4; final form d0b861653f8c). It never reached linux-4.9.y, and OpenIPC's `sigmastar-infinity6e` kernel still has it.
- **Backport:** with the double-free on a submit error (c43f28dfdc46, in 4.9-stable after 4.9.84), as OpenIPC/linux#280.
- **Runs:** two kernels from one tree, differing only in `devio.c`, flashed alternately on .232; zero-copy forced on (`now_link.zc`), confirmed by 8 `/dev/bus/usb` mappings in `/proc/<pid>/maps`; 8733BU ground. Logs: `bench/logs/2026-11-21-usbfs-backport/`.

  | Run | Kernel | Length | venc datagrams/s | `rx.parse_abort` | `rx.fcs_host` |
  |---|---|---|---|---|---|
  | k0 | unpatched `#8` | 120 s | 584 | 8 | 0 |
  | k0b | unpatched `#8` | 300 s | 582 | 19 | 1 |
  | k1 | patched `#12` | 300 s | 583 | **0** | **0** |
  | k0c | unpatched `#8` | 300 s | 759 | 491 | 1 |
  | k1b | patched `#12` | 300 s | 585 | **0** | **0** |

- **Counterpart:**
  - the unpatched failure count varies widely between runs (19 to 491), for reasons this test cannot see;
  - `rx.fcs_host` counts only this link's frames;
  - near field;
  - waybeam-now ships with zero-copy off regardless: other cameras run unpatched kernels.

### 2026-11-21 frames that never air: a bulk transfer of an exact bulk-size multiple (RTL8812EU, RTL8812BU)
- **Symptom:** on a quiet channel the receiver counted about one lost frame every 15–40 s. Every lost frame was one with no CCX report at all (t1: 10 lost, 10 unreported; t2: 4 of 4; t3: 3 of 3). The chip never sent them, and USB reported no error.
- **Cause:** devourer sends a frame that isn't aggregated on its sync bulk path, which has no ZLP. When the 48-byte descriptor plus the MPDU is an exact multiple of the bulk max packet size (512 at USB2, 1024 at USB3), the chip drops the frame unreported. One video datagram in a few thousand has such a length. The vendor drivers pad 8 bytes in exactly that case; devourer did so only for aggregated transfers.
- **Proof:** every 50th frame cut to a chosen length, lifetime off, CCX reports on, 90 s per arm. 8812EU `0bda:a81a` on .232 (USB2) or 8812BU `0bda:b812@6-1` on the dev host (USB3), both into the 8733BU `0bda:f72b@1-1.2`. Raw logs: `bench/logs/2026-11-21-rxfilter-A/` (`f976`, `f984`, `g976`, `m2`) and `bench/logs/2026-11-21-x86-8812bu/` (`x976`, `x984`, `y976`).

  | Sender | 976 B before (48 + 976 = 1024) | 984 B before (control) | 976 B with the fix |
  |---|---|---|---|
  | 8812EU, USB2 | 804 of 807 lost | 2 of 806 | **0 of 1193** |
  | 8812BU, USB3 | 976 of 1009 lost | 0 of 1000 | **0 of 1000** |

  - Unforced (`m2`, 180 s): 4 lost, each in a second with such a send; 2 more such sends got through, so it is not certain per send.
- **Fix:** the snokvist fork `2d54fec` (snokvist/devourer#5), vendored here. The 8733B and Jaguar1 single-frame paths are not changed or measured.
- **Counterpart:**
  - the 8812EU arms ran on the SSC338Q, the 8812BU arms on x86;
  - the 8733BU only sends receipts here, so its path was not exercised.

### 2026-11-21 the chip lifetime against a keyframe-sized burst (RTL8812BU → RTL8733BU)
- **Why:** venc hands a whole frame to waybeam-now at once, so its last datagram waits in the chip for all the ones before it. A frame bigger than the lifetime's worth of airtime loses its tail.
- **Setup:** both adapters on the dev host, ch36, MCS4. Sender 8812BU `0bda:b812@6-1` (USB3) at −40 qdb, receiver 8733BU `0bda:f72b@1-1.2` at −96 qdb. A feeder imitates venc: 30 frames/s at 6.4 Mbit/s in 1400-byte datagrams, and every 30th frame six times the average (about 160 kB, an IDR). `now_link` from a bench-only branch (lifetime by env, per-frame CCX reports). 90 s per arm. Raw logs: `bench/logs/2026-11-21-x86-8812bu/` (`L20`, `L68`).

  | Chip lifetime | Lost of about 60 200 | Dropped by the chip (CCX state 2) | Mean wait in chip | Longest wait |
  |---|---|---|---|---|
  | 20 ms | **6 406 (10.6 %)** | 2 952 reported | 7.2 ms | 25 ms |
  | 68 ms | **187 (0.3 %)** | 167 | 11.5 ms | 69 ms |

  - The wait is the CCX report's `queue_time_raw` read as 256 µs units. That unit is inferred: at 20 ms no delivered frame read over 102 raw (26 ms), which 1 ms units cannot give.
  - The 8812BU's firmware drops some CCX reports by itself, so loss is counted by the receiver.
- **Counterpart:**
  - .232's real venc (8812EU, 8822E) at about 580 datagrams/s without such keyframes: the chip wait was 1.8 ms p50, 5.4 ms p99, 9 ms max at 20 ms (120 s, about 67 000 reports, `bench/logs/2026-11-21-rxfilter-A/t1`). A longer lifetime changes nothing for frames like these.
  - one 2-second interference burst on .232 at 20 ms made the chip drop 32 frames (`t2`); with the lifetime off, a similar one cost 0 (`t3`). Both are single events, not rates.
  - a 68 ms lifetime still drops the tail of a frame longer than 68 ms on air (0.3 % here), and every frame behind a large one now waits up to 68 ms instead of being dropped.
- **Decision:** the operator set 68 ms (D21).

### 2026-11-21 chip RX filter maps on the camera, quiet channel (RTL8812EU on .232 → RTL8733BU)
- **Question:** how much of the camera's receive work is frames nobody asked for, and does dropping them in the chip help?
- **Step 0, what the camera hears** (120 s, filters open, 834 reports/s): ACK 594/s (71 %, the ACKs for our own video), CTS 52, RTS 51, BlockAck 47, our receipts 41.5, beacons 40, QoS data 4.3, firmware C2H about 1. The ground heard 800/s, 603/s of them our video.
- **Setup:** a bench-only poke (branch `bench/rx-hist`, never merged) writes the RX filter maps after the arm: 0x06A0 management, 0x06A2 control, 0x06A4 data, each a bit per subtype, read back to check. Both ends the same maps. 60 s windows, ch36, MCS4. Raw logs: `bench/logs/2026-11-21-rxfilter-A/` (`c1`, `f1`, `all`, `c2`).

  | Arm | Maps (mgmt, ctrl, data) | Camera reports/s | Camera CPU, ms/s | Retry share | Lost |
  |---|---|---|---|---|---|
  | c1, control | ffff, ffff, ffff | 778 | 115.8 | 0.10 % | 7 |
  | f1 | ffff, 0000, ffff | 89 | 98.7 | 0.13 % | 10 |
  | all | 0000, 0000, 0001 | 42 | 95.0 | 0.16 % | 10 |
  | c2, control | ffff, ffff, ffff | 978 | 119.5 | 0.19 % | 14 |

  - Receipts held at about 40/s both ways and the link never went down. The chip still handles its own ACKs with the control map closed.
  - The retry share was highest in the last control, so its rise is the channel, not the filters.
  - The ground (x86) went 774 → 675 → 629 reports/s at about 41 ms/s CPU either way.
  - The lost frames were the bulk-multiple fault (entry above), not the filters.
- **Counterpart:**
  - the saving is about 2 % of one core on the camera, roughly a sixth of `now_link`'s CPU. Most of its CPU goes to sending video, which the filters do not touch;
  - a quiet channel only. A busy one (another link's unicast on the channel) is where an address filter would matter, and that arm has not run;
  - the earlier review's guess that firmware reports dominate was wrong: they run at about 1/s.
- **Not built:** the filter options in devourer (`DeviceConfig::Rx::filter`, `SetRxFilter`). Plan and open questions: `~/.claude/plans/devourer-rx-filters.md` on the dev host.

### 2026-11-21 chip RX filters on a busy channel, and the two devourer switches (RTL8812EU on .232 → RTL8733BU)
- **Question:** which chip RX filters are worth keeping once a neighbour's link shares the channel?
- **The neighbour:** the 8812BU on the dev host (`0bda:b812@6-1`, link id 7777, no peer). It sends 350 frames/s of 1400 B at MCS4 with one retry, so 700 foreign unicast frames/s go on air. Bench-only `NOW_FLOOD=1` lets `now_bench` send with no peer.
- **Setup:**
  - venc on the camera (8812EU, −48 qdb) to the 8733BU ground (−96 qdb), ch36, MCS4, 68 ms lifetime.
  - Filters on both ends, from branch `bench/rx-hist` (never merged): first as register pokes, then as the devourer switches below.
  - 75 s arms (60 s window) without TX reports for CPU; 300 s arms (280 s window) with TX reports to classify loss.
  - Raw logs: `bench/logs/2026-11-21-rxfilter-busy/`, `bench/logs/2026-11-21-rxfilter-x86/`; the camera's stderr (register readbacks) in `bench/logs/2026-11-21-camera-tmp/`.
- **What the camera hears unfiltered:** 1,600–1,900 reports/s. Of these, 740–1,015 are foreign unicast (the neighbour's data, plus other networks' RTS and BlockAck), 750 are the ACKs for our own video, and about 115 are group frames.

  | Arm, busy channel (pokes) | Camera reports/s | Camera CPU, ms/s | Retry share | Lost |
  |---|---|---|---|---|
  | b0, control | 1,877 | 155.0 | 2.70 % | 0 |
  | bA, address filter (RCR AAP off) | 866 | 138.5 | 3.20 % | 0 |
  | bM, maps 0000,0000,0001 | 743 | 140.8 | 3.57 % | 6 |
  | bMA, maps + address | 76 | 107.3 | 2.64 % | 45 |
  | bCA, control map 0 + address | 116 | 111.8 | 2.35 % | 0 |
  | b1, b2, b3, controls | 1,602–1,781 | 153.0–156.3 | 2.24–2.66 % | 0 |
  | bMA2, bMA3, maps + address | 76–77 | 109.3–111.2 | 2.20–2.36 % | 0 |

  - The address filter and the control map are the only two that pay. The management map, the data-subtype map and a BSSID check would remove fewer than 75 frames/s together, so they were dropped.
- **The loss bursts are the channel.** The losses came in short bursts (one to six seconds in a run), almost all chip lifetime drops (TX report state 2: L0's single loss and 2 of A2's 123 were not), with receipts also gapped. Over the 300 s runs:

  | Run (300 s, in order) | Filters | Lost | Seconds with a chip wait > 20 ms |
  |---|---|---|---|
  | L0 | none | 1 | 1 |
  | L1 | control map 0 + address | 64 | 5 |
  | A1 | address | 0 | 1 |
  | CA2 | control map 0 + address | 0 | 0 |
  | A2 | address | 123 | 13 |
  | CA3 | control map 0 + address | 160 | 36 |
  | L0b | none | 29 | 9 |

  The channel got busier through the afternoon whatever the filters were; the unfiltered L0b lost frames the same way.
- **The devourer switches** (`DeviceConfig::Rx::drop_ctrl` = RXFLTMAP1 0, `own_addr_only` = RCR AAP off with APM|AM|AB on; OpenIPC/devourer#595, `09a0ba6` on master `636c2f3`). The readbacks on both ends matched (8812EU RCR `f410400e`, 8733BU `9000000e`, map1 `0000`).

  | Arm (75 s) | Channel | Camera reports/s | Camera CPU, ms/s | Retry share | Lost | Receipts/s |
  |---|---|---|---|---|---|---|
  | K0, control | busy | 1,602 | 155.0 | 2.21 % | 0 | 34.0 |
  | K1, switches | busy | 113 | 112.8 | 2.37 % | 0 | 32.5 |
  | K0b, control | busy | 1,586 | 153.2 | 2.24 % | 0 | 33.9 |
  | K1b, switches | busy | 116 | 113.5 | 2.30 % | 1 | 34.5 |
  | Q0, control | quiet | 882 | 135.0 | 0.20 % | 0 | 39.2 |
  | Q1, switches | quiet | 88 | 110.5 | 0.18 % | 0 | 39.4 |

  - **The ACKs for our own frames still work with control frames dropped**, on all three families. On the dev host, quiet channel, 60 s runs (window from 10 s to the end):

    | Sender → receiver | Switches | Retry share | Lost | Sender reports/s |
    |---|---|---|---|---|
    | 8812BU → 8733BU | off | 0.47 % | 0 | 109 |
    | 8812BU → 8733BU | on | 0.37 % | 0 | 85 |
    | 8733BU → 8812BU | off | 0.26 % | 0 | 740 |
    | 8733BU → 8812BU | on | 0.14 % | 0 | 80 |

    The 8812BU's map 1 is already `0fff` by default (ACK and CTS dropped), so it gains less.
- **Counterpart:**
  - the saving is 27 % of `now_link`'s camera CPU on the busy channel and 18 % on the quiet one, about 4 % and 2.5 % of one core. The ground (x86) moved about 2 ms/s on the busy channel and 0.3 ms/s on the quiet one;
  - `drop_ctrl` starves anything on the host that reads control frames (a beamformee needs NDPA);
  - the 8812BU passed about 2 foreign unicast frames/s with the address filter on; what they are was not traced;
  - not measured: the 8812CU, a USB3 sender, a long soak with the switches shipped on in `now_link`.
- **Decision pending:** the devourer switches are upstream as OpenIPC/devourer#595 (operator: upstream only what the trials show adds value). Whether `now_link` turns them on by default is the operator's call.

### 2026-11-21 the RTL8733BU and the bulk-multiple fault (8733BU → 8812BU, dev host)
- **Question:** does the 8733B have the fault fixed on Jaguar2/3 by OpenIPC/devourer#592, and does its own pad hold?
- **Setup:** the 8733BU (USB2, MPS 512, 40-byte descriptor) sends to the 8812BU, ch36, MCS4, 60 s. `NOW_FORCE_LEN=984` cuts every 50th frame longer than 984 B to 984 B (658 of 34,091 frames: shorter frames are not counted), so descriptor + MPDU = 1024. Raw logs: `bench/logs/2026-11-21-rxfilter-x86/` (`F984`, `N984`).

  | Build | Frames cut to 984 B | Lost |
  |---|---|---|
  | the 8733B pad through the shared helpers (OpenIPC/devourer#596) | 658 | 0 |
  | pad forced off (negative control) | 652 | 637 |

- **Counterpart:** the fault is real on the 8733B, and the pad it already had on master prevents it. Not measured: USB3, and the 8812AU (Jaguar1).


### 2026-11-21 the RTL8812AU (Jaguar1) and the bulk-multiple fault: not affected (8812AU → 8733BU, dev host)
- **Setup:** the 8812AU `0bda:8812@8-1` (USB3, MPS 1024, 40-byte descriptor) sends to the 8733BU `0bda:f72b@1-1.2`, ch36, MCS4, at −72 qdb. A bench build with Jaguar1 switched on (waybeam-now does not build it). devourer's Jaguar1 single-frame path adds no pad (`RtlJaguarDevice::send_packet` builds with `pkt_offset` 0). `NOW_FORCE_LEN=984` cuts every 50th frame longer than 984 B to 984 B, so descriptor + MPDU = 1024. Raw logs: `bench/logs/2026-11-21-8812au-bulk/` (`J984`, 60 s; `J984u`, 20 s with usbmon).

  | Run | Frames cut to 984 B | Sent | Lost |
  |---|---|---|---|
  | `J984`, 60 s | 662 | 34 278 | **0** |
  | `J984u`, 20 s | about 11/s | 10 580 | **0** |

- **The test could have failed:** usbmon on bus 8 during `J984u` saw 56 bulk-OUT transfers of exactly 1024 bytes in 5 s. All completed with status 0, and none was followed by a zero-length packet. So the 8812A chip takes an exact-multiple transfer without a ZLP; no pad is needed and no devourer change follows.
- **Counterpart:** USB3 only. At USB2 (MPS 512) the same 1024-byte transfer is also an exact multiple, but it was not run.

### 2026-11-21 the ACK timeout: how long a failed attempt waits (RTL8812BU ↔ RTL8733BU)
- **Why:** every failed attempt waits the whole ACK window before it retries. waybeam-now had it fixed at devourer's 128 µs, which is sized for about 15 km of round trip. The link is meant for up to 500 m.
- **Setup:** both adapters on the dev host, ch36, MCS4, 1400 B, retry 16, lifetime 68 ms, fast retry on. 8812BU `0bda:b812@6-1` at −40 qdb, 8733BU `0bda:f72b@1-1.2` at −96 qdb. `now_bench --ack-timeout-us N` on both ends (only the sender's matters). CCX reports on. 20 s per arm, window 4–18 s; repeats 40 s, window 4–38 s. Raw logs: `bench/logs/2026-11-21-ack-timeout/` (arm names below).
- **Dead peer** (receiver `--no-ack`, sender saturating, so the chip airs back to back and copies/s = 1 / time per attempt):

  | Sender → receiver | 128 µs | 64 µs | 33 µs |
  |---|---|---|---|
  | 8812BU → 8733BU, copies heard/s (`D128b`, `D64b`, `D33b`) | 1 580 (633 µs per attempt) | 1 781 (561 µs) | 1 774 (564 µs) |
  | 8733BU → 8812BU, airings/s from CCX (`D128a`, `D64a`, `D33a`) | 1 826 (548 µs) | 2 035 (491 µs) | 2 060 (485 µs) |

  - 128 → 64 saves 57–72 µs per failed attempt, about the 64 µs taken off.
  - 64 → 33 saves 0–6 µs, not 31: below about 64 µs something else sets the wait. So 33 buys nothing and gives up range.
  - The 8812BU's own CCX airing count is not used here: at saturation it counts frames that expired in the queue before airing as one airing each.
- **Live peer** (receiver ACKs, 500 frames/s):

  | Sender | ACK timeout | Airings per frame | Retry share (receiver) | Lost |
  |---|---|---|---|---|
  | 8812BU (`L128b`, `L64b`, `L33b`) | 128 / 64 / 33 µs | 1.01 / 1.01 / 1.00 | 0.40 / 0.48 / 0.25 % | 0 / 0 / 0 |
  | 8733BU (`L128a`, `L64a`, `L33a`) | 128 / 64 / 33 µs | 1.00 / 1.01 / 1.02 | 0.28 / 0.84 / 1.35 % | 0 / 0 / 0 |
  | 8733BU, 40 s repeats (`L128a2`, `L64a2`, `L33a2`) | 128 / 64 / 33 µs | 1.01 / 1.01 / 1.01 | 0.67 / 0.57 / 0.60 % | 0 / 0 / 0 |
  | 8812BU, control (`L8b`) | **8 µs** | **4.28** | **71 %** | **120** |
  | 8733BU, control (`L8a`) | **8 µs** | **8.76** | **86 %** | **179** |

  - The 8 µs control is shorter than the ACK takes to arrive, so the setting reaches the chip on both.
  - The first 8733BU arms looked like a trend; the interleaved 40 s repeats show none.
- **Counterpart:**
  - near field only. At 64 µs devourer's own sizing (about 6.7 µs per km of round trip plus about 50 µs) covers about 2 km of round trip, about 1 km one way. 500 m is not measured;
  - on a healthy link (retry share 0.2–2.4 %) the saving is negligible airtime. It counts during a fade: about 12 % more attempts fit in the 68 ms lifetime, and a full 17-airing chain is about 1 ms shorter;
  - the 8812EU (Jaguar3) and the 8812CU are not measured; devourer programs the same register on them. Jaguar1 (8812AU) is not built here.
- **Decision:** the operator set 64 µs as the default and the floor (D22). The 8 µs control above ran before the floor existed.
- **Also measured:** the 8733BU does give one CCX report per frame (300/s at 300 frames/s, airings and final rate filled in). devourer reloads its firmware at every bring-up for that. `ARCHITECTURE.md` §8 said it had none.

### 2026-11-21 D23: blind sending while the link is down, on each sender chip
- **Why:** with D23, a sender whose link is down keeps sending, to the group address, so each frame airs once and needs no ACK. Each target chip must send that way.
- **Setup:** ch36, MCS4, 1400 B, 500 frames/s, 20 s per arm. `now_bench --mute` on the receiver: it sends nothing (no ACKs, no receipts), so the sender's link never comes up. That is the case D23 is for, where the return path fails first. The live arm is the same pair with a normal receiver. Counted over the receiver's whole seconds, without its first and last partial ones. Raw logs: `bench/logs/2026-11-21-blind/`.
  - 8812BU `0bda:b812@6-1` (USB3) at −40 qdb and 8812CU `0bda:c812@1-1` (USB2) at −40 qdb send to each other on the dev host.
  - 8812EU `0bda:a81a` on .232 (`now_bench` built for the SSC338Q) at −48 qdb sends to the 8812BU.
  - 8733BU `0bda:f72b@1-1.2` (USB2) at −96 qdb (its floor), and once at −64, sends to the 8812BU.

  | Sender (arm) | Receiver | Delivered/s of 500 | Worst second | Sent blind | Airings per frame (CCX) |
  |---|---|---|---|---|---|
  | 8812BU (`M_BU`) | 8812CU, muted | 494.8 (99.0 %) | 481 | 100 % | — (no ACK, no report) |
  | 8812BU (`L_BU`) | 8812CU | 500.0 | 499 | 0.5 % (before link-up) | 1.01 |
  | 8812CU (`M_CU`) | 8812BU, muted | 498.2 (99.6 %) | 494 | 100 % | — |
  | 8812CU (`L_CU`) | 8812BU | 500.0 | 500 | 0.4 % | 1.19 |
  | 8812EU (`M_EU`) | 8812BU, muted | 498.8 (99.8 %) | 496 | 100 % | — |
  | 8812EU (`L_EU`) | 8812BU | 500.0 | 496 | 0.2 % | 1.03 |
  | 8733BU at −96 qdb (`M_3B`) | 8812BU, muted | 484.1 (96.8 %) | 429 | 100 % | — |
  | 8733BU at −96 qdb (`L_3B`) | 8812BU | 500.0 | 500 | 0.1 % | 1.06 |
  | 8733BU at −64 qdb (`M_3B64`) | 8812BU, muted | 499.2 (99.8 %) | 497 | 100 % | — |

- **The switch back, on hardware** (`F_BU`): the 8812BU sent for 45 s. The 8812CU listened muted for 12 s, then ran as a normal peer. The sender was blind for 32 s (the muted receiver got 492–498/s), and in the first second the receipts arrived it sent 16 frames blind (about 32 ms), then unicast at 1.01 airings, 0 lost.
- **The 8733BU's** higher blind loss at −96 qdb is its floor power, not the chip: at −64 it is 99.8 %. With ACKs the same −96 run delivered 100 % at 1.06 airings, so retries were hiding a lossier air. A blind frame has no such cover.
- **Counterpart:**
  - near field: blind sending lost 0.2–1 % here, where ACKs lost 0. Every frame lost in the air stays lost;
  - the range gain is not measured: there is no attenuator, so nothing here shows where the return path fails first;
  - `--mute` cuts the whole return path. A return path that fails part of the time keeps the link up, with ACK retries, until 1 s passes without a receipt.

### 2026-11-21 D24 on live video: the RX filters on, after the re-vendor (RTL8812EU on .232 → RTL8733BU)
- **Setup:** venc on the camera, `now_link` at both ends, ch36, MCS4, 68 ms lifetime, 8812EU at −48 qdb, 8733BU at −96 qdb. The same session's channel, back to back: first the build before the re-vendor (filters off), then devourer `c15672a` + the AC knobs with D24 (filters on). The camera's `now_link` CPU is user+sys over 30 s, read from `/proc`. Logs: `bench/logs/2026-11-21-live/` (ground) and `/tmp` on the camera.

  | Build | Camera CPU, ms/s | Link | Lost | Retry share |
  |---|---|---|---|---|
  | filters off (D23 build) | 143 | up | 0 | — |
  | filters on (D24) | 113 | up | 0 | 0.26 % (85 of 33,328) |

- Receipts (group-addressed) still pass with `own_addr_only` on, and so did the 143 frames sent blind before link-up (D23).
- **Counterpart:** one 30 s window per build, not interleaved; the earlier interleaved A/B on this pair (155 → 113 busy, 135 → 110 quiet) is the stronger measure.

### 2026-11-21 D25: the health report and the TX-report sensor on the camera (RTL8812EU on .232 → RTL8733BU)
- **Setup:** live venc video, both ends running `now_link` with the health report, ch36, MCS4, 8812EU at −48 qdb, 8733BU at −96 qdb. The camera's `now_link` CPU is user+sys over 30 s from `/proc`, one window per build, back to back. Logs: `bench/logs/2026-11-21-live/` (ground).

  | Build | TX reports | Camera CPU, ms/s |
  |---|---|---|
  | D24 (no reports) | off | 113 |
  | health, every frame | 1 in 1 (about 775/s) | 189 |
  | health, sampled | 1 in 8 (about 100/s) | 132 |

- Both ends' `/health` said `good` with no reasons. Camera: 774–784 delivered/s, 1.00 airings per frame, 0 dropped in the chip, RSSI −35 dBm. Ground: 770 video frames/s received, 0 lost, RSSI −28 dBm. The page loaded from both (`GET /` 200).
- **Decision:** one report in 8 (`now_link --tx-report`, default 8, 0 = off). The per-second airings mean needs only a sample; loss is counted in full from the receipts.
- **Counterpart:** single 30 s windows, not interleaved; no fade, so `degraded` and its reasons were exercised only by the unit test (`tests/health_test.cpp`).

### 2026-11-21 D23 amended and D26: blind video at MCS2, STBC from the two-chain senders
- **Why:** a blind frame gets no retry, so it should go at the floor rate. STBC adds transmit diversity on the senders with two TX chains (8812BU, CU, EU). The 8733BU has one and cannot send STBC, so the question is whether every receiver, the 8733BU included, decodes it.
- **Setup:** ch36, home MCS4, 1400 B, 500 frames/s, about 20 s per arm, `now_bench`. A `--mute` receiver sends nothing, so the sender's link stays down and every frame goes blind (as in the D23 entry). The receiver counts this link's frames that its chip flagged STBC (`rx.stbc`, new). Power: 8812BU −40, 8812CU −40, 8812EU −48, 8733BU −96 qdb. Rate code 14 is MCS2 and 16 is MCS4. Raw logs: `bench/logs/2026-11-21-stbc/`.

  | Arm | Sender (STBC) | Receiver | Delivered/s of 500 | Rate | Flagged STBC |
  |---|---|---|---|---|---|
  | A | 8812BU (on) | 8733BU, muted | 493–500 | MCS2 | all |
  | B | 8812BU (on) | 8733BU, live peer | 500, 0 lost | MCS4 | all |
  | C (control) | 8812BU (`--no-stbc`) | 8733BU, muted | 483–499 | MCS2 | none |
  | D | 8812EU (on) | 8812BU, muted | 495–501 | MCS2 | all |
  | E | 8812BU (on) | 8812EU, muted | 497–502 | MCS2 | all |
  | F | 8812CU (on) | 8812BU, muted | 495–500 | MCS2 | all |
  | G | 8812EU (on) | 8812CU, muted | 496–500 | MCS2 | all |

- **Live video:** camera 8812EU (STBC on) → 8733BU ground, `now_link`, 267 s. 200,152 video datagrams delivered; all 210,852 frames heard from the camera flagged STBC; verdict `good` every second. The 8733BU's frames went without STBC (camera `rx.stbc` 0).
- **Findings:** blind video goes at MCS2 (D23); all three two-chain chips send STBC, and all four target chips decode it, the one-antenna 8733BU included: STBC needs two antennas only at the sender. The control arm shows the flag is real; it reads 0 when the sender sends without STBC.
- **Counterpart:** near field only, so no margin gain is measured here: the arms with and without STBC deliver the same within noise. The gain of MCS2 and STBC needs the range test.

### 2026-11-21 D3 amended: the ground's venc FEC filter on live video (RTL8812EU on .232 → RTL8812BU)

- **Setup:**
  - Camera .232: venc 0.87.0 with RS parity (coordination `protocols/venc-fec.md`; venc `feature/rs-fec`), 60 fps, `video0.bitrate` 8000 as the total, `unix://now-video`, payload 1400; `now_link` at this PR, 8812EU at −48 qdb, ch36, link 5742.
  - Ground: 8812BU `0bda:b812@6-1` at −40 qdb, near field, `--video-out udp://127.0.0.1:5600`, `--mute` for the blind arms.
  - The operator moved the scene throughout. Each arm ran 80 s; the counts below are the steady window 3–63 s after video started, from the pcaps and the ground NDJSON, filtered to the media SSRC. Analysis: the venc FEC session.
- **Raw logs:** `bench/logs/2026-11-21-fec/{B60off,B60on,K60on,OLD60on,W60on}*` (pcap of lo:5600, both ends' NDJSON, venc transport status before and after).

  | Arm | Ground | Air loss | Broken frames out | Recovered / failed blocks | Video kbit/s |
  |---|---|---|---|---|---|
  | B60off | filter, blind, FEC off (control) | 0.684 % (303) | 227 (6.31 %) | — | 7913 |
  | B60on | filter, blind, FEC on | 0.358 % (157) | 6 (0.17 %) | 96 / 5 | 6345 |
  | K60on | filter, ACK, FEC on | 0 | 0 | 0 / 0 | 6351 |
  | OLD60on | no filter (#29 build), blind, FEC on | 0.196 % | 53 (1.47 %) | — | 6341 + 1584 parity |
  | W60on | filter, blind, FEC on, bitrate 7000 written at 40 s | 0.117 % | 1 (the write's IDR) | 42 / 0 | 6350 → about 5530 |

- **Findings:**
  - Broken frames: 37× fewer than the control; about 20× after normalising to B60on's own air loss (the control breaks 0.75 frames per lost packet). The plan's criterion was 10×.
  - The 5 steady-state failed blocks are bursts of 3–4 packets in frames of about 10, more than r. 6 more failed in the first 3 s, on the camera's startup input backlog.
  - Rate: parity is 25.0 % of the wire; video + parity 7925 kbit/s against 7913 with FEC off.
  - Latency: marker jitter p99/max 19.1/23.2 ms through the filter with loss, against 19.7/22.9 ms with no filter. The filter adds nothing measurable.
  - Without the filter the stream still decodes: OLD60on.pcap, parity included, through `rtph265depay ! h265parse ! avdec_h265` decoded 4576 frames with no error or warning.
  - A bitrate write keeps 60 fps; the camera CPU stayed mostly idle.
- **Counterpart:**
  - near field only, at 0.1–0.7 % air loss: the bursts of a fading link are not tested;
  - the ground was the 8812BU, the 8812EU of the earlier traces being off USB; off and on share it, so the comparison holds;
  - venc puts all six slices of a picture in one NAL, so a failed block breaks the whole picture. Per-slice packetization is the next step (operator, 2026-11-21).

### 2026-11-21 D27: datagrams up to 3800 bytes (RTL8812EU on .232 → RTL8812BU)

- **Setup:**
  - Camera .232: venc 0.87.1 per-slice trial (`perslice2`, one RTP NAL per slice), started at 60 fps, `video0.bitrate` 8000, FEC off (venc's FEC rule still capped the payload at 1400), `outgoing.maxPayloadSize` written live per arm. `now_link` was the bench build `bench/jumbo-3800` (7478440: `kMaxPayload` 3800, still version 1), run by hand.
  - Ground: 8812BU `0bda:b812@6-1` at −40 qdb, near field, the same bench build. Blind arms with `--mute`. Output to `udp://127.0.0.1:5600`.
  - The operator moved the scene throughout. Each arm ran 80 s. Ground counts are whole-run; the broken-frame counts are for the steady window 3–63 s, from the pcaps (venc session's decode).
- **Raw logs:** `bench/logs/2026-11-21-jumbo/{J1400,J2800,J3700,K3700}*` (pcap of lo:5600, both ends' NDJSON, venc status).

  | Arm | Payload | Datagrams per frame | Ground rx / lost | Loss per datagram | Expired on the camera | Broken frames | Loss bursts (length: count) |
  |---|---|---|---|---|---|---|---|
  | J1400 | 1400 | 15.76 | 74,336 / 326 | 0.437 % | 0 | 5.20 % | {1:168, 2:15, 3:3, 4:7, 5:1} |
  | J2800 | 2800 | 10.00 | 47,178 / 202 | 0.426 % | 4 | 3.28 % | {1:111, 2:9, 3:4} |
  | J3700 | 3700 | 6.04 | 28,539 / 88 | 0.307 % | 26 | 1.97 % | {1:64, 2:5, 3:1} |
  | K3700 | 3700, ACK | 6.06 | 28,648 / 0 | — | 13 | 0.03 % (1, before link-up) | — |

- **Findings:**
  - Loss per datagram did not rise with 2.6× the length, so 2.6× fewer datagrams per frame means 2.6× fewer broken frames with FEC off. Every arm decodes from a mid-stream start.
  - ACK mode at 3700: 123 retries for 28,420 delivered (0.43 %), against 169 for 62,976 (0.27 %) at 1400 in the per-slice round's K60on. Fewer retries in all, slightly more per datagram.
- **Counterpart:**
  - Near field: here loss comes as events (bursts, collisions), not bit errors. At range, a 2.6× longer frame is more likely to take a bit error. Repeat at range before choosing a size.
  - With FEC on, RS gets coarser at the same 25 %. The venc session's replay at 60 fps: about 2.3 parity per frame at 1400 against 1.2 at 3780, and unrecovered frames 0.002 % against 0.04 % at 0.4 % independent loss.
  - The camera's host queue expired datagrams at 2800 and 3700 (4 and 26 in 80 s; 0 at 1400). All of them fell in the first second, the startup backlog, where larger datagrams drain more slowly; none in steady state (rechecked per second in the next entry).

### 2026-11-21 D27 in use: venc's automatic payload size with FEC on (RTL8812EU on .232 → RTL8812BU)

- **Setup:**
  - Camera .232: venc 0.87.2 `autopay` (venc #141 on #138/#139: per-slice NALs, equal fragments, FEC on; with FEC on the payload is 3/2 × the smoothed mean slice size, floor 1400, ceiling `maxPayloadSize`), started at 100 fps, `video0.bitrate` 8000. `/usr/bin/now_link` is WIRE v2 (`main` 6b43adb). The arms ran a v2 build with `tx.wait_max_ms` / `tx.send_max_us` (`feature/tx-timing`) on both ends.
  - Ground: 8812BU `0bda:b812@6-1` at −40 qdb, near field, `--video-out udp://127.0.0.1:5600`; blind arms with `--mute`.
  - The operator moved the scene throughout. Each arm ran 80 s; counts are whole-run.
- **Raw logs:** `bench/logs/2026-11-21-autopay/*` (pcap of lo:5600, both ends' NDJSON, venc status with `rtpPayload`).

  | Arm | fps | Payload (`rtpPayload`) | Datagrams per frame incl. parity | Lost | Recovered / failed blocks | Queue wait max | Send call max |
  |---|---|---|---|---|---|---|---|
  | A100p1400 | 100 | 1400 | 9.9 | 229 | 168 / 16 | 4 ms | 7.8 ms |
  | A100auto | 100 | ~1980 | 7.5 | 139 | 105 / 7 | 5 ms | 3.2 ms |
  | A60p1400 | 60 | 1400 | 13.6 | 178 | 137 / 4 | 5 ms | 3.0 ms |
  | A60auto | 60 | ~3250 | 7.4 | 108 | 91 / 3 | 5 ms | 3.1 ms |
  | A30p1400 | 30 | 1400 | 25.5 | 176 | 161 / 5 | 7 ms | 2.6 ms |
  | A30auto | 30 | 3780 | 13.1 | 125 | 106 / 3 | 6 ms | 2.0 ms |
  | K60auto (ACK) | 60 | ~3330 | 7.4 | 0 | — | 7 ms | 2.6 ms |

- **Findings:**
  - The automatic size cuts datagrams per frame by 25 % at 100 fps and by half at 60 and 30, as venc's replay predicted (10.2 → 7.35, 13.6 → 7.3, 26 → 13).
  - Failed blocks did not rise; they fell with the datagram count (16 → 7, 4 → 3, 5 → 3).
  - Video waited at most 7 ms in the host queue, against the 20 ms deadline. Every expiry (13, 12 and 5 in the auto arms) fell in the first second, the startup backlog. A send call took at most 3.2 ms at the large sizes.
  - ACK at ~3330: 89 retries for 34,889 delivered (0.26 %), the same share as 1400 (0.27 %, per-slice K60on).
  - Broken frames after the filter (venc session's decode, from 1 s after the stream starts): 100 fps 11/7557 → 6/7557, 60 fps 3/4526 → 3/4530, 30 fps 1/2266 → 1/2351, K60auto 0. The automatic size is never worse.
- **Counterpart:**
  - Near field only. Loss is event-like here; at range it grows with frame length, and RS at the same 25 % is coarser with larger symbols (venc's replay). Repeat at range before making the automatic size the default.
  - One 80 s arm per cell; the broken-frame counts come from the venc session's decode of these pcaps.

### 2026-11-21 MT7612U as the ground (probe; D10: ground only, ruled 2026-11-21)

- **Adapters:** MT7612U `0e8d:7612@1-3` (USB 2, 6 bulk-OUT endpoints) as the ground, role 1. RTL8812BU `0bda:b812@6-1` as the sender, role 0. Both on this host, near field, −40 qdB each, channel 100, link 4e55 (kept apart from the camera's link).
- **Build:** `feature/mt7612u-ground` (`DEVOURER_MT7612U` on). `radio.cpp` refuses an MT76 chip as the end that sends video (`RadioCfg::sends_video`), because it has no chip lifetime (D20).
- **Logs:** `bench/logs/2026-11-21-mt7612u/`.
- **Startup:** chip MT7612U, firmware from `/lib/firmware/mediatek`, STBC on, retry 16, responder on the derived address. devourer warns that ACK timeout 64 µs (D22) and RX-pool backpressure cannot be set. As camera (`now_link --role 0`) it exits 2: "ground only".
- **Cell 1 (200 pps, MCS4), responder on / off:**
  - the MT7612U heard 2,164 / 17,018 frames, of which 23 / 14,868 were retries;
  - the sender saw 1,800 delivered, 0 lost;
  - the MT7612U's receipts reached the sender: 356 / 348 heard.

  PASS: its responder ACKs.
- **Cell 2 (saturated 1400 B, responder on), MCS2/3/4/5:**
  - delivered 13.2 / 16.1 / 20.9 / 24.0 Mbit/s;
  - retry share ≤ 0.25 %;
  - send call p99 1.6 / 1.4 / 1.1 / 1.0 ms.

  PASS: MCS2 is above the 11.5 kill line, 0.7 below the RTL8812BU/8733BU pair's 13.9. The loss at saturation is the sender's chip lifetime, as on every pair.
- **`now_link` both ends, 3800 B video** (3 datagrams per frame, 60 frames/s, 6.6 Mbit/s), plus ground control at 10/s, 30 s:
  - video 5,400 / 5,400, in order, all STBC, latency p50/p99 2.5 / 6.0 ms;
  - control 300 / 300 delivered, 0 retried, p50/p99 0.8 / 1.8 ms. The unicast slowdown waybeam-link saw toward a peer that never answers does not appear with a live ACKer.
- **Muted (D23, sent blind at MCS2):** video 5,298 / 5,400 (1.9 % lost, no retries), p99 8.3 ms.
- **Reopened ~10 times** with SIGTERM between runs: no replug needed.
- **Missing on this chip:** RX filters (D24), ACK timeout (D22), TX reports (D25), the host FCS check (every frame counts as `unverified`). Only the sender's chip lifetime bounds video (D20), so the camera must be a Realtek.
- **Live venc video, 2026-11-21 evening:**
  - **Camera:** CV610 `.181`, venc 0.85.6, 1280x720 at 100 fps, 8000 kbps, 1 slice, payload 1400, no FEC. It sent `unix://now-video` into `now_link` (musl build, run from `/tmp`) on an RTL8733BU `0bda:f72b`, at −40 qdB.
  - **Ground:** `now_link --role 1`, `--video-out udp://127.0.0.1:5600` into the workstation viewer.
  - **Arm A, MT7612U ground at −40 qdB, ch 36, 330 s:**
    - video: 258,025 sent, 1 lost, 4.3 % retried, every packet forwarded;
    - receipts: **35.7 % lost at the camera, in bursts**;
    - link down 2 s (1,609 frames blind);
    - the MT7612U arrived at the camera at **−29 dBm**.
  - **Arm B (counterpart), RTL8812BU ground at −40 qdB, ch 36, first 240 s:**
    - receipts 1.9 % lost; video 0.2 % retried;
    - link down 0 s; −42 dBm at the camera.
    - From about 22:09 another camera (.232) booted onto the same link and channel, so the last 90 s are discarded.
  - **Arm C, MT7612U ground at −80 qdB, ch 100, link 4e55, 128 s:**
    - receipts 1.1 % lost; video 1.4 % retried;
    - link down 0 s; −44 dBm at the camera.
  - **Reading:** at the same offset the MT7612U is about 13 dB louder than the RTL8812BU (its default power is higher), so at bench distance it overloaded the single-chain 8733BU. That cost receipts and ACKs. At a matched level it is in line with the RTL8812BU.
  - **Counterpart:**
    - near field only;
    - arm C ran on another channel and only 128 s;
    - the remaining retry gap (1.4 % vs 0.2 %) is not explained.
- **Not yet run:**
  - cell 5 (dead peer);
  - range.

### 2026-11-21 RTL8812AU as the ground (D10: ground only at first; camera below)

- **Adapters:**
  - RTL8812AU `0bda:8812@6-1` (USB 3, 3 bulk-OUT endpoints, firmware built into devourer) as the ground, role 1, at −40 qdB;
  - CV610 `.181` RTL8733BU `0bda:f72b` as the camera, at −40 qdB.
  - Channel 100, link 4e55, near field.
- **Build:** `feature/8812au-ground` (`DEVOURER_JAGUAR1` on). `radio.cpp` now allows only the RTL8733B, 8822B, 8822C and 8822E on the end that sends video, so any other chip is ground only. As camera the 8812AU exits 2.
- **Logs:** `bench/logs/2026-11-21-8812au/`.
- **Startup:** up in 0.85 s, STBC on, responder armed.
- **Live CV610 venc** (1280x720 at 100 fps, 8000 kbps, 1 slice, payload 1400), 330 s:
  - video: 258,835 sent, 0 lost, **0.33 % retried**; the ground forwarded every packet;
  - receipts: 2.97 % lost at the camera; link down 0 s, 8 frames blind;
  - the 8812AU arrived at the camera at −39 dBm;
  - host FCS checked: 0 bad, 0 unverified.
- **Gaps:**
  - RX filters inert (D24);
  - TX reports: 0 reached the health report (D25). Likely `radio.cpp` drops reports flagged `bmc`, and Jaguar1 sets BMC on every frame; not checked.
- **Counterpart:** the RTL8812BU and MT7612U grounds with the same camera (`2026-11-21-mt7612u`): receipts 1.9 % / 1.1 % lost, retries 0.2 % / 1.4 %. Near field only.
- **Not yet run:** 3800 B, cell 5, range.

### 2026-11-21 RTL8812AU as the camera (devourer fork `661170f`)

- **Adapters:** RTL8812AU `0bda:8812@6-1` as the camera (role 0) at −40 qdB; MT7612U `0e8d:7612@1-3` as the ground (role 1) at −80 qdB. Channel 100, link 4e55, near field, `now_bench`.
- **Logs:** `bench/logs/2026-11-21-8812au/`. Prefixes: `d20-` stock vs knobs, `k-`/`r1-`/`r2-` knob split (debug build), `v-` final build, `flt2-`/`oao3-` RX filters.
- **Deaf peer** (ground `--no-ack`), MCS4, 500 pps:
  - stock (MGMT, no lifetime): delivered age p50/p99/max **5.0 s / 9.5 s / 9.5 s**;
  - final build: **67.6 / 68.9 / 69.2 ms**.
- **BE fast retry costs the 8812A throughput.** Saturated MCS2, 7–10 s runs, interleaved:

  | Knobs | Delivered, Mbit/s |
  |---|---|
  | all three | 3.5 · 6.9 · 10.1 |
  | BE + lifetime | 11.3 · 12.2 · 13.6 |
  | BE only | 6.4 · 13.0 · 13.8 |
  | stock | 8.9 · 12.0 · 12.7 |

  Clearing the 3 ms BE TXOP is the cost. Without fast retry the deaf peer's max age was still 68.9 ms (68.7 ms with it), so devourer's Jaguar1 skips it.
- **Final build, healthy link:**
  - cell 2 MCS2/3/4/5: **12.1** / 16.3 / 23.2 / 28.0 Mbit/s (MCS2 above the 11.5 kill line);
  - cell 1: 12 retries of 2,165 with ACKs, 3,492 of 4,916 without;
  - TX reports: 1,800 counted, 1.007 airings per frame. Unicast reports now carry bmc=0 (1,999), receipts bmc=1 (405).
- **RX filters, off → on** (debug overrides):
  - `drop_ctrl`: 200 → 0 control frames/s at the camera (the ground's ACKs), delivery unchanged;
  - `own_addr_only`: 855 → 77 frames/s at an RTL8812AU listening on another address, while a CV610 8733BU camera sent unicast video to an MT7612U ground on the same link. The 77 are the two ends' group receipts.
- **Smoke on the vendored tree** (`s-`, `s1-`, `s2-`):
  - deaf peer: max age 70.7 ms;
  - TX reports: 1,199 counted;
  - no control frames at the host;
  - saturated MCS2: 9.8, then 12.6 and 13.7 Mbit/s, interleaved with stock at 12.3 and 13.0.
- **Counterpart:**
  - near field, one unit each, short runs;
  - saturated throughput varies run to run (stock 8.9–13.0; one 9.8 run on the knobs);
  - live venc through an 8812AU camera: run 2026-11-21, next entry.

### 2026-11-21 RTL8812AU camera: live venc, and the knobs-off control

- **Adapters:** as above (8812AU camera at −40 qdB, MT7612U ground at −80 qdB, channel 100, link 4e55, near field).
- **Logs:** `bench/logs/2026-11-21-8812au/livecam/` (live), `bench/logs/2026-11-21-8812au/ctl/` (control).
- **Live venc, 323 s, `now_link` built from main `8751ade`.**
  - Path: CV610 venc 0.85.6 at 8000 kbit/s with 1400 B payloads sends `udp://` over Ethernet to this host. socat relays it to `@now-video`, because `--video-in` binds Unix sockets only. The 8812AU sends it as the camera.
  - Camera:

    | Video in | Sent | Delivered | Lost | Retried | Expired | Overflowed | Blind |
    |---|---|---|---|---|---|---|---|
    | 241,159 | 241,159 | 241,159 | 0 | 2,516 (1.04 %) | 0 | 0 | 0 |

  - Camera timing: link up all 323 s; queue wait max 2 ms; send call max 2.0 ms; MCS4 throughout.
  - Ground: 241,159 received and forwarded; 8,228 duplicates dropped; health `rx_lost` 0.
  - TX reports: 30,163 unicast, all ok, 1.045 airings per frame.
  - Decode: gstreamer decoded 1,000 frames of the ground's output with no errors.
  - **Counterpart:** the CV610's 8733BU camera into an 8812AU ground earlier the same day: 0 lost, 0.33 % retried. This run's 1.04 % comes from the 8812AU sending, in the near field. The Ethernet relay adds host jitter that a camera board does not have.
- **Knobs-off control.** `now_bench --lifetime-us 0` with the debug overrides `DBG_DC=0 DBG_OA=0`, so every devourer knob is off. Build A is devourer `551df91`, upstream's Jaguar1 code; build B is `661170f`. Runs interleaved A, B, A, B.

  | Run | A (stock Jaguar1) | B (fork) |
  |---|---|---|
  | Saturated MCS2, kbit/s | 10,384 · 11,006 | 10,550 · 11,128 |
  | Camera host RX frames (7 s) | 213 · 225 | 243 · 232 |
  | Unicast TX reports | 0 · 0 | 7,193 · 7,822 |
  | Deaf peer, delivered age max | 3.1 s | 3.0 s |

  - With the knobs off, throughput, host RX and the unbounded deaf-peer age match stock.
  - The one difference is the TX descriptor's BMC bit, which now follows addr1. Stock marks every frame broadcast, so a report reader sees no unicast reports.
- **Lifetime unit.** Deaf peer, build B, knobs on: 20,000 µs gives a max of **21.0 ms**, and 68,000 µs gives **70.1 ms**. The unit is 256 µs; the vendor header's 128 µs would give about 10 and 34 ms.
- **Fork review fixes** (snokvist/devourer#7: endpoint map, 32-bit env clamp, one knob helper), smoke on the bench:
  - deaf peer max 69.5 ms;
  - saturated MCS2 11,162 kbit/s, against 11,389 for B in the same session.

### 2026-11-22 D29: WIRE v3 control tag on air (RTL8812EU on .232 → MT7612U)

Camera .232 (SSC338Q, RTL8812EU `0bda:a81a`, −48 qdB, live venc video),
ground this host (MT7612U `0e8d:7612@1-3`, −80 qdB), channel 100, both on
`feature/control-auth` (`3733bba` plus the `idle` status). Control: 50
datagrams/s of 100 B from `tools/dgram_app.py` on the ground; the camera
echoes every control datagram back (`--control-out` = its own
`--control-in`), so the ground's receiver sees the round trip. Raw logs:
`bench/logs/2026-11-22-v3/`.

| Run | Keys | Control sent | Echoed back | Bad tags | Nonce moves | Ground status | Camera status |
|---|---|---|---|---|---|---|---|
| t1, 60 s | same | 2,600 | 2,600 | 0 | 0 | ok | ok |
| t2, 80 s, camera restarted at 35 s | same | 3,600 | 3,501 | ground 6, camera 41 | ground 1 | ok (1 s waiting) | ok |
| t3b, 40 s | different | 1,600 | 0 | camera 1,600 | 0 | idle | key mismatch (mid-run) |
| t4, 40 s | camera none | 1,600 (all expired in the queue) | 0 | 0 | 0 | peer has no key | no key |

- t1 round trip, ground → camera → ground: p50 2.8 ms, p99 11.7 ms, max
  21.8 ms, 0 out of order. Video ran alongside (about 1,000 datagrams/s
  received) in every run, with any key setting.
- t2: the link was down about 1 s across the restart. The ground moved its
  nonce once and dropped 6 frames tagged for its old nonce (one receipt
  interval); the restarted camera dropped 41 tagged for the dead process's
  nonce (the second before the ground heard the restart). The 99 datagrams
  not echoed are that gap. No second move on either side.
- t4: a keyless camera refuses `--control-in` at start (exit 64).
- t5, 40 s, same key, after the `/simplify` refactor (`bafa322`): 1,600 of
  1,600 echoed, p50 3.6 ms, p99 10.8 ms, 0 bad tags.
- **Counterpart:** one camera and one ground, near field, short runs, one
  restart (of the camera only; a ground restart is covered by
  `tests/link_test.cpp` only). The first t3 run showed the ground reading
  `ok` with a mismatched key: an end that receives no control cannot see a
  mismatch, so `ok` now needs a verified control datagram in the last 5 s,
  and `idle` says nothing arrived.

### 2026-11-22 D29 follow-up: restarts, size limit, other grounds, CPU, hash speed

Same setup as the entry above unless noted (camera .232 RTL8812EU, −48 qdB;
ground MT7612U, −80 qdB; ch100; control echoed by the camera). Builds:
`feature/control-auth` at `b380877` (the faster hash and the stale-input
drop). Raw logs: `bench/logs/2026-11-22-v3/t6…t13`.

| Run | What | Sent | Echoed | Nonce moves | Bad tags | Notes |
|---|---|---|---|---|---|---|
| t6, 80 s | ground restarted at 35 s | 3,600 | 3,479 | camera 1 | camera 29 | 81 overflowed the new ground's 32-deep queue while it waited for the camera's nonce; 29 were its backlog, tagged for the nonce the camera then left |
| t7, 80 s | both restarted at 35 s | 3,600 | 3,516 | 0 | 0 | worst round trip **673 ms**: input queued in the kernel during bring-up (below) |
| t7b, 80 s | t7 again, with the stale-input drop | 3,600 | 3,498 | 0 | 0 | 85 stale datagrams dropped at start; worst round trip 90 ms |
| t8a, 30 s | 3,793 B control (one over) | 440 | 0 | 0 | 0 | all 440 refused at input (`in.bad`), none on the air |
| t8b, 30 s | 3,792 B control (the limit) | 440 | 440 | 0 | 0 | 3,836-byte MPDUs through the MT7612U; round trip p99 16 ms |
| t10, 60 s | ground RTL8812EU (local, −48 qdB) | 2,600 | 2,549 | 0 | 0 | 49 stale at the slower bring-up; p99 11.9 ms |
| t11, 60 s | ground RTL8812CU (−48 qdB) | 2,600 | 2,524 | 0 | 0 | 75 stale; p99 11.7 ms |
| t12, 30 s | camera keyed, ground no key | 1,100 | 0 | 0 | 0 | ground `no key`, camera `peer has no key`; video flows |
| t13, 194 s | soak (planned 300 s, cut to the 3-minute rule) | 9,590 echoed | | 0 | 0 | link up all 194 s; every second from the third on ≥ 45 of 50; 0 FEC failed blocks |

- **Stale input (fixed in `b380877`).** `now_link` binds its sockets before
  the radio comes up and starts reading after; what an application sent in
  between waited in the kernel and was stamped when read, so no deadline saw
  that age. In t6 the nonce move happened to discard it; in t7 it was
  delivered 673 ms late. The reader now drops what is queued when it starts
  (`in.stale`). At a camera start that is about 200 venc datagrams (about
  0.2 s of video), which used to go out late in one burst.
- **A sender restart costs control already queued**: up to one queue (32
  datagrams, 200 ms) tagged for a nonce the receiver is about to leave, plus
  the time the link is down. That follows from D29: an untagged epoch
  change must not reset the receiver's control state.
- **Camera CPU, `now_link`, % of one core, 50 s per arm, live video:**

  | Arm | CPU |
  |---|---|
  | almost no control (1/s) | 15.7 |
  | 100/s × 3,792 B each way, new hash | 21.9 · 21.9 |
  | the same, old (byte-wise) hash | 21.0 · 22.7 |

  Control at that rate (about 3 Mbit/s each way) costs about 6 points of a
  core; the hash's share of it is below the run-to-run spread (expected
  0.6 points, spread 1.7). The same load raised the round trip (p50 11–27
  ms, p99 31–68 ms) and cost video 69 and 197 datagrams of 60,000 in two
  runs: control goes first (D13) and takes airtime from video at that rate.
- **Hash speed** (`36134e7`, whole 8-byte words in `update()`), per control
  tag, old → new, the same digests on 400,000 random inputs:

  | MPDU | x86 dev host | SSC338Q (Cortex-A7, live video running) |
  |---|---|---|
  | 45 B | 60 → 25 ns | 974 → 632 ns |
  | 144 B | 170 → 51 ns | 2,542 → 1,468 ns |
  | 1,044 B | 1,185 → 289 ns | 16.9 → 9.1 µs |
  | 3,828 B | 4,090 → 1,064 ns | 61.3 → 32.8 µs |

  The camera build has NEON enabled, but the hash compiles to scalar code:
  it is one serial chain of 64-bit add, rotate and xor.
- **Counterpart:** one camera adapter (RTL8812EU), three grounds, near field,
  short runs; the CPU arms are single runs of 50 s with live video, so only
  differences above about 2 points mean anything.

### 2026-11-22 D32: the tunnel and the RC slot on air (RTL8812EU on .232 → three grounds)

Camera .232 (RTL8812EU, −48 qdB, live venc video unless noted), grounds on
this host: MT7612U (−80 qdB), RTL8812EU and RTL8812CU (−48 qdB). Channel 100,
both ends `--psk --tun`, `feature/tunnel-rc` at `6a25cb3`. RC: 150 Hz CRSF
RC-channels frames from the ground to 10.5.0.1:14550 (nothing listens there
on .232). Raw logs: `bench/logs/2026-11-22-tun/`.

| Run | Ground | Load | RC delivered / sent | RC longest gap per second, p50 / p90 / max | Camera lost, ground's receipts | Video |
|---|---|---|---|---|---|---|
| r1, 60 s | MT7612U | ping 5/s | 6,080 / 6,600 (7.9 % lost) | 15 / 20 / 26 ms | 9.6 % | 0 FEC failed blocks |
| r1, 60 s | RTL8812EU | ping | 5,885 / 6,600 (10.8 %) | 19 / 26 / 33 ms | 9.7 % | 1 failed block |
| r1, 60 s | RTL8812CU | ping | 5,909 / 6,600 (10.5 %) | 20 / 26 / 27 ms | 12.2 % | 2 failed blocks |
| r1, 45 s | MT7612U | ping, camera video **off** | 3,836 / 4,349 (11.8 %) | 20 / 26 / 27 ms | 11.9 % | – |
| r2, 90 s | MT7612U | bulk both ways at the cap, ping | 10,236 / 11,100 (7.8 %) | 16 / 20 / 26 ms | 6.3 % | 0 failed, 0 expired, queue wait max 8 ms |
| r3, 60 s | MT7612U | bulk ground → camera | 6,057 / 6,600 (8.2 %) | 19 / 25 / 27 ms | – | 0 failed |
| r4, 60 s | MT7612U | 400 kbit/s to 14550 (not RC) | 5,913 / 6,600 (10.4 %) | 19 / 27 / 39 ms | – | – |
| r3b, 60 s | MT7612U | bulk ground → camera, caps queue then drop | 5,891 / 6,600 (10.7 %) | 20 / 26 / 33 ms | – | 0 failed |
| r2b, 90 s | MT7612U | bulk both ways, caps queue then drop, ping | 9,836 / 11,100 (11.4 %) | 20 / 27 / 33 ms | – | 0 failed, 0 expired, queue wait max 11 ms |

- **The tunnel works.** Ping over it: 0 % loss in every run; round trip 4.3 ms
  average unloaded, 4.0 ms (max 11.5) with bulk at the cap both ways. SSH to
  10.5.0.1 works. `wbn0` is created and removed with the process on both ends;
  no route clashes on .232 (eth0 192.168.2.0/24 only).
- **RC is aired once, as ruled, and loses 8–12 %** at the camera on all three
  grounds, the same share as the ground's own receipts, also aired once. It
  is not the camera being busy: with its video off the loss is the same
  (11.8 %). It is not the radio margin: the camera heard the RTL8812EU ground
  at −32 dBm and still lost 9.7 %. It hits group-addressed frames from the
  ground: unicast control from the ground needed a retry on about 1 % of
  frames, and the camera's own group frames reach the grounds with 0.2–3.5 %
  loss. The camera reports no failed FCS, tag or duplicate for the missing
  frames: they never reach its host. The cause is open (the camera's RTL8812EU
  or its devourer receive path). **For RC it does not matter:** the longest
  gap in any second with RC flowing was 39 ms, against CRSF's failsafe of
  about 100 ms (operator). (Gaps are counted over seconds with RC arriving
  before, during and after; the second the sender stops is not a gap.)
- **Bulk TCP with the caps dropping reached about a third of the cap**, so the
  operator ruled that the caps queue, then drop (`3bb059e`). Before: one way
  (r3: 6 MB not done in 44 s; 506 packets dropped at the cap). Both ways at
  once: about 140–150 kbit/s each (r2: 835 and 2,081 dropped). A 4 KiB burst
  is about three 1,400-byte packets, so each TCP burst hits the cap and TCP
  backs off. After (r3b, r2b): about 470 kbit/s one way; about 420 up and
  340 down at once; 27–44 packets dropped instead of 506–2,081. **The cost:**
  anything else in the bulk class waits behind a transfer: ping over the
  tunnel rose to about 170 ms on average (394 ms at most, 3.5–4.3 % lost)
  while a transfer ran, against 4 ms before. Telemetry (14550) and RC keep
  their own paths. UDP is capped exactly: r4 offered 400 kbit/s to 14550 and
  4,794 of 9,636 packets were dropped at its 200 kbit/s cap, RC unaffected.
- **Video is untouched by the tunnel at its cap:** r2 had 0 FEC failed
  blocks, 0 expired, a queue wait of 8 ms at most, and the camera's
  `now_link` used 20.0 % of a core (19.0 % with only RC and ping).
- **Desktop chatter:** the ground host's discovery daemons send multicast into
  any interface; `drop_multicast` counted 12–19 per minute on the ground.
- **Counterpart:** one camera adapter, near field, runs of at most 90 s; the
  RC gap is measured at the camera from arrival times, not one-way delay.
- **After `/simplify` (`dcb13d1`, RC as a third queue stream), smoke r5, 90 s:**
  bulk both ways (about 470 up, 290 kbit/s down), 100 kbit/s to 14550, RC
  150 Hz and ping at once: RC 10,029 of 11,098 sent delivered (9.6 % lost),
  longest gap 33 ms, 2 replaced, 0 expired; 48 and 87 bulk packets dropped at
  the caps, 0 at 14550; video 0 FEC failed blocks, 0 expired; camera CPU
  21.7 %; ping 178 ms on average behind the transfers (6 % lost).

## 2026-11-22 — D30 + D31: the camera's link id, the ground's scan and pick

Camera .232, RTL8812EU (`0bda:a81a`), `--txpwr-qdb -48`, ch 100, its state
in `/tmp` per run (the service's `/etc` untouched). Grounds on the dev host:
MT7612U (`0e8d:7612@1-3`, `-80`) and RTL8812CU (`0bda:c812@5-1`, `-48`).
Raw logs: `bench/logs/2026-11-22-scan/` (t2–t6). Runs ≤ 100 s.

| Trial | Result |
|---|---|
| T1 identity | Fresh state: id drawn (6130), saved; restart: the same id, `id_from: state`; a fresh state with `--link-id 5742`: `flag`, saved. No temporary file left |
| T2 scan + pick (MT7612U on 36, camera on 100) | Listed 100 / 6130 at −29 dBm, key, no ground; pick wrote `channel` 100 and `link_id` 6130 and exited 0 |
| T3 restart on the pick | Linked good with the key; `--channel 36` ignored with a warning. A scan while linked: link down 24 s, then up by itself |
| T4 a camera held by another ground | MT7612U scanning lists it with `ago` 0 (linked); the 8812CU's link stayed up all 76 s of the camera's run |
| T5 / T6 the 8812CU scanning | 3.9 s for 25 channels, retune at most 24 ms (15 ms in T6); the page's two-tap pick restarted it on 100 / 1589, linked, 5,976 video frames until the camera's window ended |

Counterparts:

- **The MT7612U scans in 24.7 s,** not 4 s: its backend has no fast retune, so
  each channel is a full set (up to 0.85 s), and the link is down that long.
- **The camera is heard on more than its channel:** 25–30 dB weaker at +60 MHz
  (112 for 100) on both ground chips, and once at 124 (−64 to −78 dBm). The
  scan lists one row per camera, its strongest channel, and names the others;
  the log keeps every channel's own figures (`heard`). A far camera whose real
  channel reads weaker than such a leak would be listed on the wrong one.
- **A camera's own ground reads "no ground" in that ground's scan:** it is
  muted for the scan, so the camera drops it; the page marks that row current.
- Seen along the way, fixed in this branch: devourer's `tx.report` lines could
  land between a per-second line and its newline (8812CU ground).

## 2026-11-22 — first-airing loss depends on the channel: 100 bad, 44 and 52 clean

Follows the step-2 note that the camera loses 8–12 % of the ground's
aired-once frames. A read-only review then found it is not specific to group
frames: the camera misses about 10 % of every first airing, and the chip's
retries hide it for unicast. Its best-fit cause was a receiver pinned at
maximum sensitivity on DFS channels.

Camera .232 RTL8812EU (`-48`), ground RTL8812CU (`0bda:c812@5-1`, `-48`), no
key, venc video, link id `4c4c`, 60 s per channel, back to back; counts are
differences over the seconds the link was up. Raw logs:
`bench/logs/2026-11-22-loss/`.

| Channel | Ground receipts lost at the camera | Camera receipts lost at the ground | Video duplicates at the ground (ACKs the camera missed) | RSSI camera / ground |
|---|---|---|---|---|
| 100 (DFS) | 16.8 % (321 of 1,909) | 5.7 % | 5.7 % | −50 / −29 dBm |
| 44 | 3.3 % | 0.1 % | 0.8 % | −43 / −21 dBm |
| 52 (DFS) | 1.8 % | 0.2 % | 0.05 % | −43 / −22 dBm |

- **Not DFS:** ch 52 is DFS and as clean as ch 44, so the "receiver pinned
  on DFS channels" hypothesis is refuted.
- **Not signal:** −50 dBm is far above what MCS2 needs, and both directions
  lose on ch 100, the ground too (5.7 % against 0.1–0.2 %).
- **Open:** what occupies ch 100 here. A foreign network on 100–112 is the
  likeliest; the per-second line does not carry the radio's foreign or CRC
  counters, so these runs cannot show it. The camera is set to ch 100 since
  ch 36 went bad on the same day.
- **Counterpart:** one run per channel, 49 s each, one ground chip; a busy
  neighbour can come and go.

## 2026-11-22 — D32: the synced jump on air

Camera .232 RTL8812EU (`-48`), keyed (`--psk`), its state in `/tmp/ns-j`;
grounds RTL8812CU (`0bda:c812@5-1`, `-48`) and MT7612U (`0e8d:7612@1-3`,
`-80`), keyed, page on :8097. Both start on ch 44, link 5742. Jumps posted to
`/jump?channel=N`. Raw logs: `bench/logs/2026-11-22-jump/`.

| Trial | Result |
|---|---|
| J1, 8812CU, 44 → 52 → 44 in one 90 s run | Both ends logged announce/armed, retune, commit, twice; both state files end on 44. The link was up all 78 s of the ground's report; `/live` showed the new channel committed about 2.5 s after the request. A scan posted during the second jump: 409 "a jump is under way" |
| J2, MT7612U, 44 → 52, the camera killed (SIGTERM) 1.5 s after the request | The camera had armed and retuned, not committed: its state stays 44 (the power-cut case). The ground heard nothing on 52 and went back to 44 at 10 s, writing nothing |

Health: each jump's seconds read `jump` (4 seconds per jump in J1, one with
`rx_lost` too); J2's trial seconds read `down,jump`.

Counterparts:

- **One run per ground chip,** both near field; a jump at range, or onto a
  busy channel (ch 100 here loses 5–17 % of first airings), is not tested.
- **J2 kills the camera, not the ground.** A ground killed mid-trial boots
  its stored channel by the same rule (no commit before the 2 s), not run.
- **A lost JUMP was not forced:** with ten copies 50 ms apart none was lost;
  the camera-killed case covers what a camera that never moved looks like
  to the ground.

J3, the final code (after `/simplify`), 8812CU ground, 90 s: 44 → 52 from the
page's Move control (two taps; the pill read "moving to 52", then good on 52
with video flowing), back to 44 by `POST /jump`. A scan and a pick posted
during the second jump: 409 "a scan or a jump is under way"; a jump to the
current channel: 409 "already on that channel". Both ends committed both
times and end on 44; the link was up all 78 s.
## 2026-11-22 — D33: retry limit 16 against 6, with venc FEC

Both ends at the same `--retry` (the camera's video, the ground's control and
tunnel; RC is aired once either way). Camera .232 RTL8812EU (`-48`), keyed,
`--tun`, venc with its RS parity on; grounds RTL8812CU (`-48`) and MT7612U
(`-80`). 90 s per arm under one load: 3 MB up and 2 MB down over the tunnel
(SSH), 150 Hz CRSF RC and 50 kbit/s telemetry to 10.5.0.1:14550, 5/s ping.
Raw logs: `bench/logs/2026-11-22-retry/` (`r<ch>-<ground>-<retry>`).

| Arm | Video judged lost | FEC rebuilt | FEC failed blocks | Seconds good / degraded / down | RC lost, longest gap | Ping avg, lost |
|---|---|---|---|---|---|---|
| ch 100, 8812CU, 16 | 2 | 1 | 2 | 73 / 13 / 4 | 11.2 %, 34 ms | 177 ms, 3.3 % |
| ch 100, 8812CU, 6 | 38 | 34 | 3 | 43 / 42 / 5 | 10.4 %, 27 ms | 194 ms, 4.3 % |
| ch 100, MT7612U, 16 | 0 | 0 | 0 | 89 / 0 / 5 | 8.8 %, 27 ms | 188 ms, 6.0 % |
| ch 100, MT7612U, 6 | 0 | 0 | 0 | 89 / 0 / 5 | 8.8 %, 33 ms | 187 ms, 5.3 % |
| ch 44, 8812CU, 16 | 0 | 0 | 3 | 83 / 2 / 5 | 3.9 %, 26 ms | 151 ms, 5.3 % |
| ch 44, 8812CU, 6 | 4 | 4 | 3 | 79 / 6 / 5 | 3.4 %, 20 ms | 175 ms, 6.0 % |

- **Retry 6 only shows where first airings are lost often:** ch 100 with the
  8812CU ground, the worst pairing of the day (see the channel entry above).
  There it lost 38 frames to the limit; FEC rebuilt 34, one block more failed.
  With the MT7612U ground, or on ch 44, the difference is within a handful.
- **The verdict reads the raw loss:** 42 degraded seconds against 13 on
  ch 100, though the decoder got all but one more block. D25's raw-loss share
  is one of the things D33 sets.
- **Nothing else moved:** no video expired or overflowed in any arm (queue
  wait max 7–19 ms); the bulk transfers, RC and ping are alike at 16 and 6.
- **The failed blocks with no loss** (ch 44, 16: 3 failed, 0 lost) come from
  the link's first and last seconds, when video goes blind.

Counterparts:

- **One run per arm, back to back,** on two ground chips; the RTL8812AU and
  RTL8733BU were not plugged in, and the camera is only the RTL8812EU.
- **Near field,** −20 to −50 dBm: at range the retry limit matters more, in
  the direction of the ch 100 rows.
- The operator rules on D33; `--retry` stays at 16 until then.

## 2026-11-22 — stale frames at a ground start (RTL8812EU)

**Found by** a peer's player: at every ground start, audio jumped about 63
packets (1.26 s) and video showed one gap, with `rx_lost` 0.

**Setup.** .232 camera (`227502f`, venc audio on the video socket), ch 100,
link 5742. Ground on the dev host, `--video-out udp://127.0.0.1:5600`,
captured from before the ground starts (`tcpdump` on `lo`). Raw:
`bench/logs/joingap/`.

| Ground | Build | First forwarded, then the jump | Audio missing | Video missing |
|---|---|---|---|---|
| RTL8812EU (1-1) | `227502f` | 2 audio, 5 video | 62 | 1,119 |
| RTL8812EU (1-1) | this fix, first form | none | 0 | 0 (`rx.stale` 13) |
| RTL8812EU (1-1) | this fix, final | none | 0 | 0 (`rx.stale` 56; the MT7612U ground also up) |
| MT7612U (1-3) | `227502f` | none | 0 | 0 |

**Cause, timed with a debug build** (host µs per RX callback, the 802.11
sequence number): 1.5 ms after `InitWrite` returns, the RTL8812EU hands up 8
frames, sequence 3065–3072. The next frame is 1,425 sequence numbers later
(about 1.2 s), and from there the stream is live. The chip buffered those 8
during its own initialization and was deaf for the rest of it. The RX queue
never filled. `now_link`'s main loop starts 36 ms after the RX start.

**Fix:** before its main loop, `now_link` drains the RX queue with
`pop_rx(&fr, 0)` and counts it as `rx.stale`, as the inputs already do (D5). `rx.queue_full` now reports the RX queue's
overflow, which `now_link` never printed.

**Counterparts:**
- **One run per arm.** In the final arm, the 1-2 packet gaps later in the
  run match that ground's own `rx_lost` (ch 100 loss, and it was not the
  camera's acking peer).
- **`now_bench`** has the same backlog: a sample of about 1 s in its latency
  statistics at a start beside a running sender, and the deaf time counted as
  lost (seen 2026-12-31, `r145-c36-bu-m4`). Not changed.
- **2026-12-31: the timing no longer held,** and the backlog came through again:
  see "LDPC resends, a busy channel, and stale frames at a start".
- **The fix rests on timing:** the backlog arrived at +1.5 ms, the loop
  started at +36 ms on x86. A slower ground widens that margin, since only
  the loop start moves.
- **The MT7612U** showed no backlog. The RTL8812BU, CU and AU, and the
  RTL8733BU, were not tried.
- **The cost:** the first ~36 ms of live frames are dropped with the
  backlog, once per start.

## 2026-11-22 — the first CV610 on air, and the camera-set checks

**Setup.**
- Camera .181: Hi3516CV610, IMX662, RTL8733BU (0bda:f72b), on the builder
  lean image with venc 0.90.0 and the bundle (now_link `e91369e`).
- Ground: MT7612U on the dev host (1-3), keyed, `--tun`, ch 44, link 5743.
- The ground counted the stream at UDP 5600 for 10–15 s per arm: RTP gaps
  per payload type, and slices and IDRs per frame from the H.265 NAL headers.

| Arm | Link | Video at the ground | FEC | Camera queue |
|---|---|---|---|---|
| CV610 stock venc config (1 slice, 1 s IDR GOP), 2600 kb/s, 117 s | up 117/117, tunnel ping 5/5 at about 3 ms, RSSI −43 | PT 97 and 98, 0 gaps | 0 rebuilt, 0 failed | `stale` 0, `queue_full` 0 |
| Release config at 2600 kb/s (`racing`, 6 slices) | up, tunnel 5/5 at about 3 ms | 100.0 fps, 6 slices in all 1,500 frames, 0 IDR, 0 gaps | 0 failed | — |
| Release config at 8000 kb/s, 65 s | up 65/65, RSSI −42 | 100.0 fps, about 6.4 Mb/s arriving; gaps: 1 video, 4 audio in 20 s | 19 rebuilt, **4 failed** | **155 video expired** |

**SSC338Q control,** .232 on its release image: RTL8812EU, ch 100, link
5742, keyed, at 8000 kb/s. Link up, tunnel 5/5 at about 3 ms, 100.0 fps.
1,492 of 1,500 frames showed 6 slices; the other 8 counted 12, i.e. two
frames run together where no end-of-frame marker was seen, with 0 RTP gaps.
No IDRs, and audio had 0 gaps.

**Reading.**
- The CV610 backend runs the standard intra refresh and slices exactly as
  Star6E does.
- At 8000 kb/s the 8733BU pairing on ch 44 loses a little where 2600 kb/s
  lost nothing. Not yet explained: the channel, the 8733BU's BCC-only RX, or
  its airtime at MCS 4. The set ships at 8000 kb/s (operator); this is to be
  troubleshot.

**Counterparts:**
- One run per arm, a static scene, near field.
- The 8000 kb/s arm ran right after the bitrate was changed live; its
  `expired_video` counts since now_link's start, which includes about 8 min
  with no ground.

## 2026-11-23 — the ear (D35), near field: P0 two grounds, P1 one ground with an ear

**Setup.**
- Camera: .232 (SSC338Q, RTL8812EU, link 5742, ch 124, now_link 948d796, venc 0.90.1 with FEC).
- Ground: the dev host. RTL8812CU `0bda:c812@1-1` (−12 dBm) and RTL8812BU `0bda:b812@6-1` (−26 dBm), same desk.
- **Every ground ran `--mute`,** so nothing transmitted to the camera (TX video 0, control 0). The camera's link was down, so it sent blind (D23): each frame aired once, with no retries. This is the operator's case for diversity.
- **Raw logs:** `bench/logs/2026-11-23-ear-p0-p1/` (not committed, per `.gitignore`). Video loss is counted from RTP sequence numbers at `--video-out`, after FEC (`union.py`). The rest is recounted from the per-second lines.
- **P0** (no code, now_link 948d796): two processes, one per adapter, for 164 s. The union of their outputs was counted over the 140 s both ran.
- **P1** (this branch): one process, `--adapter` 8812CU and `--ear` 8812BU, for 163 s; its output was counted for 110 s. The CPU baseline was the same process without `--ear`, for 40 s.

| | 8812CU alone (P0) | 8812BU alone (P0) | P0 union | P1: 8812CU + ear |
|---|---|---|---|---|
| Video lost after FEC | 4 / 125,383 (0.003 %) | 0.668 % | 0 | 0 / 99,082 |
| FEC failed blocks | 4 | 346 | — | 0 |
| FEC rebuilt | 23 | 1,086 | — | 7 |
| Only via the ear (`ear.only`) | — | — | 4 | 46 |
| Late copies, delivered (`ear.late`) | — | — | — | 524 (0.29 % of 180,187) |
| CPU of one core | 4.5 % (no ear, 40 s) | — | — | 5.0 % |

**Reading.**
- The ear fills what the link's adapter misses, and the output was clean. **But single-ground loss was under 1 %, so near field cannot show the gain:** P0 is inconclusive by its own rule, and range or attenuation must decide.
- Copies out of order are common, 0.29 % of frames, from the USB skew between the two adapters. The proposed rule delivers them at once; the old §7.6 rule would have dropped all 524. The FEC filter then saw no reordered gap: 0 failed blocks.
- The ear costs about 0.5 % of a core.
- At start the link adapter's queue overflows while the ear is brought up (`queue_full` 1,484, all before the main loop). Those frames are dropped as stale anyway (see the 2026-11-22 entry above).

**Counterparts:**
- Near field, a static scene, one run per arm.
- The two P0 grounds started a few seconds apart; the union was counted only over the span both ran.
- No transmitting-ground cell was run (link up with retries). Whether the ear ever ACKs needs the camera's TX reports, which this bench could not read.

## 2026-11-24 — D37: camera video holds (.142, 8733BU at MCS2)

CV610 venc 0.90.4 over `unix://`; ground now-studio. One run per arm, 45 s windows.

| Offered | Arm | venc fps | held ms/s | ground damaged | frame age p99 |
|---|---|---|---|---|---|
| 720p100 14 Mbit/s | before D37 (host drops) | 100 | — | 45 % | 18.9 ms |
| 720p100 14 Mbit/s | Frame drop on stall | 78–82 | 869–877 | 5–8 % | 16–19 ms |
| 720p100 14 Mbit/s | Stall drain FPS decimation | 77–81 | 863–872 | 0 | 13–14 ms |
| 720p100 8 Mbit/s | either mode | 100 | 207–222 | 0 | ~12 ms |
| 1080p60 8 Mbit/s | Stall drain | 60 | 287 | 0 | 21.6 ms |
| 1080p60 14 Mbit/s | Stall drain / Frame drop | 50 / 49 | 880 / 875 | 0 / 5.5 % | 22 ms |

- **Before D37,** the send blocked for 5–7 ms, but the 20 ms host deadline dropped 13 % of video mid-frame.
- **With D37:** 0 expired, 0 overflow, 0 chip drops.
- **RTP clock against the encoder's PTS:** −0.01 ms over 45 s while decimating.
- **Packets per frame (1400 B):** 720p100 14 Mbit/s 14; 1080p60 8 Mbit/s 12; 1080p60 14 Mbit/s 20. The 32-deep video socket therefore holds 2.7 frames at 1080p60 8 Mbit/s, and 1.6 at 14 Mbit/s.

## 2026-11-24 — D37 health: drains against held time (bitrate sweep)

.142, 720p100, 8733BU at MCS2, venc 0.90.4, the video socket 48 deep. Each arm 56 s; "flagged" counts the seconds a rule would mark DEGRADED.

| Mode, offered | venc fps | held ms/s | drains/s (min) | held > 500 flagged | no-drain flagged |
|---|---|---|---|---|---|
| stall, 8 Mbit/s | 100.1 | 215 | 156 (100) | 0 | 0 |
| stall, 9 Mbit/s | 100.1 | 292 | 176 (98) | 0 | 0 |
| stall, 10 Mbit/s | 100.1 | 406 | 125 (25) | 6 | 0 |
| stall, 11 Mbit/s | 100.1 | 453 | 124 (68) | 19 | 0 |
| stall, 12 Mbit/s | 91.6 | 849 | 0.7 (0) | 56 | 54 |
| stall, 14 Mbit/s | 79.7 | 867 | 0 | 56 | 56 |
| frame drop, 10 Mbit/s | 100.1 | 484 | 111 (0) | 26 | 1 |
| frame drop, 14 Mbit/s | 82.7 | 867 | 0 | 56 | 56 |

- **Held time tracks airtime use,** not a shortfall: it flagged up to half the seconds at a rate the radio carried. A second without a drain marks the shortfall alone.
- **The one frame-drop second at 10 Mbit/s** held 830 ms with a standing backlog (6 retries) and no frame cut.
- **RTP against PTS:** within 0.01 ms over 45 s in every arm.

## 2026-11-24 — devourer back on plain upstream (`d76fb90`)

.142 (CV610, 8733BU camera, 720p100 at 8 Mbit/s) and an 8812BU ground on this host (`0bda:b812@6-1`), link 5743 on channel 116; an 8812AU (`0bda:8812@1-1`) listened with `now_bench` on link 0d38 (`own_addr_only` on). One 63 s window per build, ground and camera of the same build.

| | main (fork `661170f`) | plain upstream `d76fb90` |
|---|---|---|
| ground video received/s, health | 1101, GOOD 64/64 s | 1114, GOOD 64/64 s |
| camera delivered/s, lost, retried | 992, 29, 1030 | 1004, 20, 1116 |
| chip `txr.expired`, retry drops | 17, 29 | 13, 39 |
| airings per frame | 1.032 | 1.035 |
| 8812AU foreign frames/s (mean, min–max) | 80 (76–81) | 80 (78–81) |

- **The RTL8812AU keeps RCR_ADF upstream** (the fork cleared it). It changes nothing measurable here: the listener passed the same 80 frames/s (the two ends' group receipts; 855/s with the filter off, 2026-11-21).
- **New log line:** the 8812AU says once at bring-up that `be_fast_retry` does not apply to it.
## 2026-11-24 — D38: an fd adapter and `--tun-udp` (ground on this host)

.142 (CV610, 8733BU camera, `--tun`, 720p100 at 8 Mbit/s) and the ground on the 8812BU (`0bda:b812@6-1`), link 5743 on channel 116, 63 s.

- **The fd path:** a shell opened `/dev/bus/usb/006/006` as fd 5 and ran `now_link --adapter fd:5`.
  - The `up` event read `fd:5`.
  - 0 USB resets in the kernel log, against 1 for each VID:PID run the same hour.
  - Video 1100 packets/s, health GOOD 64/64 s.
  - Negative control: fd 5 on `/dev/null` refused with `libusb_wrap_sys_device: LIBUSB_ERROR_IO`, exit 2.
- **`--tun-udp 14550`, with no wbn0 on the host:**
  - CRSF RC from socket A at 50 Hz, t = 12–32 s: the ground's RC slot sent 50/s, and the camera's `rc.delivered` and `tun.rx_pkts` rose 47–50/s in exactly those seconds.
  - Socket B, another port, t = 38–48 s: 500 frames counted as `in.bad`; nothing sent, nothing at the camera.
  - The return path: busybox `tftp` on the camera to 10.5.0.2:14550 reached socket A (7 packets, its retries).

### 2026-11-27 cell B1: the 12 mode's 2200-byte datagram, saturated (RTL8812CU → MT7612U and RTL8812AU)
- **Adapters:**
  - sender: RTL8812CU `0bda:c812@5-1` (`--tx-report`);
  - responders: MT7612U `0e8d:7612@1-3` and RTL8812AU `0bda:8812@2-1`;
  - and the 8812AU as sender toward the MT7612U at MCS3.
  - ch36, −40 qdB both ends, 15 s senders, near field, commit `914eaac`. RSSI −29 to −32 dBm at the sender, −52 at the MT7612U, −44 at the 8812AU.
  - The 8733BU (in the .142 camera), the 8812BU and the 8812EU were not on the host. The three faster MCS3 senders of cell 2 are not measured.
- **Raw logs:** `bench/logs/2026-11-27-B1-8812cu-8812au/`, `…-8812cu-mt7612u/` and `…-8812cu-mt7612u-seq/`.
  - The `-seq` directory has one MT7612U receiver for 420 s, with the senders one after another. Its per-second windows agree with the sender's receipts within 1 % in all twelve runs.
  - The 8812AU's second bring-up failed (`rtw_read(0d44)` `LIBUSB_ERROR_IO`); that pair is in `failed/` and was rerun.
- **Numbers**, Mbit/s delivered by the sender's receipts (`tools/summarize.py`; MCS3 recounted from the per-second lines). 8812CU → MT7612U:

  | MCS | 1400 B | 2200 B | 2200 over 1400 | Air at 12 Mbit/s, 2200 B |
  |---|---|---|---|---|
  | 2 | 12.6 | 13.8 | +9 % | 87 % |
  | 3 | 15.3, 15.2 | 17.2, 17.4, 17.2 | +13 % | 69–70 % |
  | 4 | 20.0 | 23.6 | +18 % | 51 % |
  | 5 | 23.3 | 28.0 (121 lost: bound by the sender's offer) | — | at most 43 % |

  - Every run: airings per frame 1.02–1.03, every frame at its set rate, no retry drops, worst chain 6 (MCS5 at 2200). What was not delivered expired in the chip at the 68 ms lifetime (receiver `lat_us` p50 69 ms).
  - Per-second MCS3 at 2200: min 16.5, max 18.0.
  - 8812CU → 8812AU at MCS3: 14.4 at 1400, **16.4 at 2200 (73 % of the air at 12 Mbit/s)**.
  - 8812AU → MT7612U at MCS3: 17.2 at 1400 and 17.5 at 2200, 0 lost. These are bound by its own submission (1520 and 1000 frames/s offered; no BE fast retry, D10), so they are floors on what MCS3 carries, not saturation.
  - The fixed cost per packet, from the 8812CU's MCS3 and MCS4 rates: about 0.3 ms (§3 estimated 0.19).
- **Counterpart:**
  - The 8812CU was cell 2's slowest MCS2/3 sender (16.6 at 1400 against 17.4 for the other three). Today it did 15.2 at 1400, 9 % under its own 2026-11-20 run toward an 8812BU.
  - The responder moves MCS3 at 2200 by 1 Mbit/s (MT7612U 17.2–17.4, 8812AU 16.4).
  - 17.2 is 69.8 % of the air: three of the four MCS3 runs at 2200 sit within 0.2 Mbit/s of the line.
  - One unit of each, near field, ch36. Three runs at MCS3 2200 (plus one toward the 8812AU), two at 1400, one at every other rate.
  - The 8733BU, the camera's chip, is not measured.
- **Verdict:**
  - Kill line 1, MCS3 under 17.2 Mbit/s at 2200 bytes: **on the line.** Not crossed toward the MT7612U (17.2, 17.4, 17.2), crossed toward the 8812AU (16.4). Neither a pass nor a kill; for the operator.
  - Kill line 2, 2200 bytes no faster than 1400: **not crossed.** +12 to +14 % at MCS3 on the same pair, +9 to +18 % across MCS2–4.
  - §3's 2200-byte air estimate is overturned: 61 % at MCS3 estimated, 69–73 % measured; 44 % → 51 % at MCS4. §3 and the §9 row are changed with this entry.

### 2026-11-27 cell B1, continued: the camera's RTL8733BU as sender, and the operator's ruling
- **Setup:** `now_bench` cross-built for the CV610 (musl, `build-cv610`) and run from `/tmp` on the .142 camera, its RTL8733BU `0bda:f72b` sending; the camera's `now_link` stopped for the runs. Receiver: MT7612U `0e8d:7612@1-3` on this host, one 300 s run. ch36, −40 qdB both ends, 15 s senders, no `--tx-report`. RSSI −37 dBm at the camera, −47 at the MT7612U. Commit `914eaac`.
- **Raw logs:** `bench/logs/2026-11-27-B1-8733bu-mt7612u/`. The receiver's per-run windows agree with the camera's receipts within 0.3 %.
- **Numbers**, Mbit/s delivered, recounted from the per-second lines:

  | MCS | 1400 B | 2200 B | Air at 12 Mbit/s, 2200 B |
  |---|---|---|---|
  | 3 | 15.4, 15.7 | 17.4, 17.6, 17.8 | 67–69 % |
  | 4 | — | 22.8 | 53 % |

  - Nothing lost in any run: the camera's send call paces it (p50 0.82 ms at MCS3 2200, 0.56 ms at 1400), so nothing waits in the chip to expire. Its frames a second (986–1012 at 2200, 1372–1407 at 1400) match the 8812CU's air-bound rates, so this is what the camera can put on the air, not a CPU limit.
  - Retries at the receiver: 1.6–3.3 % of frames heard.
  - 2200 over 1400 at MCS3: +13 %.
- **Counterpart:** one unit of each, near field, ch36; the receiver is the MT7612U only (the 8812CU's runs showed the responder moves MCS3 by 1 Mbit/s). The CV610 ran nothing else but venc while `now_bench` sent.
- **Verdict:** from the camera's own chip, kill line 1 (MCS3 under 17.2 Mbit/s at 2200 bytes) is **not crossed** (17.4–17.8), though by under 4 %. Kill line 2 is not crossed (+13 %).
- **Ruling (operator, 2026-11-27):** MCS3 stays the 12 mode's floor.

### 2026-11-27 cell B2: the live swap (CV610 .142 → RTL8812CU ground)
- **Setup:**
  - Camera: the CV610 at .142 (not .232, which was not on the bench), RTL8733BU `0bda:f72b`, −40 qdB, ch104 from its state directory, link 5743, `--tun`, home MCS4. PR #73's bundle (`914eaac`) installed with `install.sh` (the camera's key and confs kept); `wbn_venc` with `FEC="keep"`. venc 0.93.0, 720p94, `lowLatency` on, 6 slices, GOP 2 s, venc FEC on.
  - Ground: this host, RTL8812CU `0bda:c812@5-1`, −40 qdB, the camera's key, `--tun`, `--video-out udp://127.0.0.1:5600`.
  - Driver (`tools/bench_mode_swap.py`): `POST /mode?kbps=12000`, 20 s, `kbps=8000`, 20 s, ten times. After each POST it polls the camera's `/live` cap and venc's `video0.bitrate` and `outgoing.maxPayloadSize` every ~10 ms for up to 2 s.
  - Control: `ping -D -i 0.02` to 10.5.0.1 over the tunnel, 50/s, ground → camera, for the whole run.
  - Video: `tcpdump` of the ground's output, 64-byte snap; reduced by RTP sequence (PT 97 only; PT 98 is another stream) and timestamp, keyframes by their VPS. A swap's window is 0.5 s before to 2 s after its POST.
- **Raw logs:** `bench/logs/2026-11-27-B2/` (`swap-driver.ndjson`, `swap-video.pcap`, `swap-ping.txt`, `ground-1.ndjson`).
- **Step 3 first:** one POST moved venc to 12000 kbit/s and 2200 bytes, the next back to 8000 and 1400; the camera's `state/cap` followed; `/tmp/wbn_venc.log` stayed empty (no refusal, venc never away).
- **Numbers (20 swaps, 416 s):**
  - POST to venc's bitrate: median 34 ms to 12000, 64 ms to 8000; worst 125 ms. The payload size changed within 2 ms of the bitrate every time. The camera's `/live` cap followed in 108–241 ms, but `/live` is published once a second, so that is the tick, not the switch: venc moving first bounds the camera's mode event.
  - Video: 39 139 frames at 94 fps, 0 timestamp gaps. 2 sequence gaps (9 packets), 3 broken frames, **none inside a swap window**.
  - Keyframes 0.46/s inside the windows against 0.51/s outside: a swap causes **no** IDR here; the only keyframes are the 2 s GOP's. The first keyframe after a POST came at 1.2–1.5 s, the GOP's next. (2026-11-28: these "keyframes" were the GOP's parameter-set repeats on ordinary P frames, not IRAPs; `tools/rtpcap.py` now counts them as `param_sets`, and only IRAPs as keyframes.)
  - Datagram sizes in the 12 mode: p50 1149, p90 1772, max 2212 bytes. venc splits each slice evenly, so at 12 Mbit/s and 6 slices a frame most datagrams are well under 2200.
  - Control: 20 086 pings, 0 lost. Round trip p50 / p99 / max: 4.6 / 9.9 / 45 ms in the 12 phases, 4.3 / 9.6 / 30 ms in the 8 phases.
  - Ground over its 1494 s: link down 0 s, FEC rebuilt 1 block and failed 4, receipts lost 63 of 59 809, home channel busy 28 % mean, 37 % max.
- **Counterpart:**
  - Near field, one camera and one ground, a static scene.
  - The control figure is a round trip, two legs; its p99 sits 0.1–0.4 ms under the 10 ms line, so the one-way p99 is under 10 ms but this run cannot say by how much.
  - The swap's timing is a poll from the host over Ethernet (about 17 ms a cycle).
- **Verdict:** none of the kill line's three parts is crossed. No frame damaged by a swap (and no IDR caused), the worst swap reached venc in 125 ms against 1 s, and control's round-trip p99 was 9.9 ms in the 12 phases.

### 2026-11-27 cell B2: what the datagram size costs the camera (CV610 .142 → RTL8812CU)
- **Setup:** as the swap run above, a fresh ground run (`ground-2.ndjson`). Three steady arms of 60 s on the same static scene, 720p94, venc FEC on:
  - A: the 8 mode, 1400 bytes (`wbn_venc` holding it);
  - B: the 12 mode, 2200 bytes (`wbn_venc` holding it);
  - C: the 12 mode, 1400 bytes (`S97wbn-venc` stopped, `outgoing.maxPayloadSize=1400` set by hand through `/api/v1/live/set`, the bitrate left at 12000).
  - Sampler (`tools/bench_size_arm.py`): the camera's `/proc` (`uptime`, `/proc/stat` `intr` and `ctxt`, the `xhci-hcd:usb1` line, `utime`+`stime` of `now_link` and venc, 100 Hz ticks) over ssh at each end of the arm, and both ends' `/health` once a second.
- **Raw logs:** `bench/logs/2026-11-27-B2/arms.ndjson` (every sample and both snapshots per arm), `ground-2.ndjson`.
- **Numbers**, per second, recounted from the snapshots and the cumulative `/health` counters:

  | Arm | `tx.video` | `now_link` CPU | venc CPU | Interrupts | USB IRQ | Context switches | `send_max_us` worst | `in.held_ms` | Retry share | Air busy (`bp`) |
  |---|---|---|---|---|---|---|---|---|---|---|
  | A, 8 mode 1400 | 1149 | 524 ms | 546 ms | 5563 | 1356 | 9128 | 7203 | 128 | 0.03 % | 26.2 % |
  | B, 12 mode 2200 | 1048 | 520 ms | 571 ms | 4958 | 1247 | 8464 | 6539 | 110 | 0.04 % | 35.5 % |
  | C, 12 mode 1400 | 1380 | 727 ms | 566 ms | 5847 | 1605 | 11 250 | 7178 | 710 | 0.05 % | 37.4 % |

  - The link stayed up through all three; the ground received what the camera sent (1149, 1048 and 1379/s).
  - `tx.video` includes venc's FEC parity. venc splits each of 6 slices a frame evenly, so the counts are well above bytes ÷ size (714, 680, 1070).
- **Counterpart:**
  - One run per arm, one scene, near field: the spread between two runs of an arm is not measured. B against A on `now_link` CPU (520 against 524 ms/s) is inside any plausible spread; C against B (+40 %) is not.
  - venc's CPU follows the bitrate (546 at 8 Mbit/s, 566–571 at 12), not the size.
  - The 1 Hz `/health` polls and the two ssh snapshots land on the camera in every arm alike.
  - The air figure is the ground's `bp`, which counts the camera's video and everything else on ch104.
- **Verdict (with B1):** 2200 bytes stays the 12 mode's size.
  - The 12 mode at 2200 bytes is at or under the 8 mode's camera cost in every column but venc's CPU, which is the bitrate's, and under the 1400-byte arm's air (35.5 % against 37.4 %).
  - At 1400 bytes the 12 mode costs 40 % more `now_link` CPU, 30 % more context switches and 29 % more USB interrupts, and venc's video waits for the link 710 ms of every second.

### 2026-11-27 cell B3: venc's FEC following the link (CV610 .142 → RTL8812CU ground)
- **Setup:**
  - Camera and ground as in B2 above: CV610 .142, RTL8733BU, −40 qdB, ch104, home MCS4, retry 7. The ground is the 8812CU, D33's lossiest ground, on this host. 720p94, the same static scene, near field.
  - The mute: `now_link --mute-usr1` (new, bench only): SIGUSR1 turns the ground's receipts off, the next one on. ACKs are still answered (devourer sets the responder at start), so this differs from `--mute` only in the second before the camera declares the link down. A run of 95 s mutes the ground 2 s at 15, 45 and 75 s.
  - Arms: `wbn_venc` with `FEC="keep"` and venc's `outgoing.fec` on, against `FEC="auto"` (`--fec-auto`, hold 10 s). The 8 mode, then the 12 mode; two runs per arm.
  - Driver (`tools/bench_fec_mute.py`): sends the signals, polls venc's `outgoing.fec` every 200 ms, reads the ground's FEC counters at both ends, and captures the ground's `--video-out` (64-byte snap). Reduced with `tools/rtpcap.py` (PT 97), windows from each mute to 4 s after it.
- **Raw logs:** `bench/logs/2026-11-27-B3/` (`<arm>-<mode>-<run>.ndjson` and `.pcap`, `ground.ndjson`).
- **Numbers**, per 95 s run, about 9 200 frames each at 94 fps:

  | Run | Damaged frames | Packets lost after the FEC filter | FEC rebuilt / failed blocks | Parity on the air | FEC toggles | Keyframes in / out of the mute windows |
  |---|---|---|---|---|---|---|
  | keep 8 a | 0 | 0 | 0 / 0 | 170/s | 0 | 0.50 / 0.50 per s |
  | keep 8 b | 0 | 0 | 1 / 0 | 166/s | 0 | 0.50 / 0.50 |
  | auto 8 a | **1** | 2 | 0 / 1 | 55/s | 6 | 0.50 / 0.50 |
  | auto 8 b | 0 | 0 | 0 / 0 | 55/s | 6 | 0.50 / 0.50 |
  | keep 12 a | 0 | 0 | 0 / 0 | 149/s | 0 | 0.50 / 0.50 |
  | keep 12 b | 0 | 0 | 0 / 0 | 152/s | 0 | 0.50 / 0.50 |
  | auto 12 a | 0 | 0 | 0 / 0 | 53/s | 6 (and one off at the start) | 0.50 / 0.50 |
  | auto 12 b | 0 | 0 | 0 / 0 | 50/s | 6 | 0.50 / 0.50 |

  - Every run's capture also cut its last frame short; that frame is not counted.
  - The toggles, every mute in every `auto` run: FEC on 1.2–1.4 s after the mute (the 1 s without a receipt, then the next statement), off 11.0–11.3 s after it, that is 9–10 s after the receipts resumed plus the link's own second to come back up.
  - auto 8 a's damaged frame: 2 packets lost 1.55 s into the second mute, 0.33 s **after** `auto` had turned FEC on; the ground counts that block failed. At that moment FEC is on in both arms. The packets led their frame; `tools/rtpcap.py` counts a frame damaged by any gap that touches it, leading packets included.
  - No mute caused a keyframe: 0.50/s inside the windows and out, the 2 s GOP's.
- **Counterpart:**
  - Near field: the blind seconds lost almost nothing in either arm (2 packets in 24 mutes), so B3 shows `auto` switching correctly and costing no keyframes, not what FEC is worth at range. Cell 6's attenuator is where that shows.
  - One camera, one ground, two runs per arm, a static scene.
  - The mute keeps the ground's ACKs.
- **Verdict:** the kill line (`auto` more broken frames than always-on beyond the spread between two runs of the same arm) is **not crossed** at this bench's resolution: one frame in four `auto` runs, against `auto`'s own run-to-run spread of 0–1, and lost at a moment when FEC was on in both arms. `auto` cut the parity on the air by two thirds (50–55/s against 149–170/s). D40 has `auto` become the default once B3 shows it working; the operator rules.
- **Ruling (operator, 2026-11-27):** `FEC=auto` is the default; `packaging/wbn_venc.conf` ships it.

### 2026-11-27 correction to B2's swap run
- `tools/rtpcap.py` on the complete `swap-video.pcap` (the first reduction read it before `tcpdump` had flushed the end): 42 328 frames over 450 s at 94 fps, 2 sequence gaps (9 packets), **2 damaged frames, none inside a swap window**; keyframes 0.46/s inside the windows, 0.51/s outside. The verdict stands.

### 2026-11-27 cell B1, continued: the RTL8812BU and RTL8812EU, and the channel's share
- **Setup:** RTL8812EU `0bda:a81a@1-1` and RTL8812BU `0bda:b812@5-1` (USB2) sending with `--tx-report`, the camera's RTL8733BU from the .142 camera (its `now_link` stopped for the runs, `now_bench` from `/tmp`), each into the MT7612U `0e8d:7612@1-3`. −40 qdB, 15 s senders, MCS3, commit `9e7ee11`.
- **First on ch36, which had filled up:** the receiver counted 400–990 foreign frames a second (90–180 during the 8733BU's earlier ch36 runs). The 8812EU delivered 16.1 and 15.9 Mbit/s at 2200 bytes and 13.3 at 1400; the 8812BU 14.5, 14.3 and 13.9. Expired at the chip lifetime, not lost to retries (airings 1.04–1.07): the senders waited for a busy channel.
- **A survey,** 8 s on each with the MT7612U: foreign frames a second 688 on ch36, 815 on 40, 444 on 48, 10 on 149, **0 on 157**.
- **Then on ch157, Mbit/s delivered** (recounted from the per-second lines; the receiver's own windows agree within 0.3 %, per-second minimum 18.0 at 2200):

  | Sender | 2200 B | 1400 B | Air at 12 Mbit/s, 2200 B |
  |---|---|---|---|
  | 8812EU | 18.4, 18.4 | 16.1 | 65 % |
  | 8812BU | 18.4, 18.4 | 16.0 | 65 % |
  | 8733BU (camera) | 18.4, 18.3 | 16.2 | 65 % |

  - Airings per frame 1.004–1.01 on the two 88x2s; retries at the receiver 1–12 a second; 0 foreign frames.
  - 2200 over 1400: +14 % on every chip.
- **Raw logs:** `bench/logs/2026-11-27-B1-eu-bu-mt7612u/` (ch36), `…-B1-chscan/`, `…-B1-eu-bu-mt7612u-ch157/`.
- **Counterpart:**
  - On a quiet channel the chip hardly matters: all three put the same 18.3–18.4 Mbit/s on the air. The earlier B1 runs, and the 8733BU's 17.4–17.8, were on ch36 with about 150 foreign frames a second; with 400–990 the 12 mode does not fit MCS3 at all. The air a channel's other users take is the 12 mode's real margin.
  - The 1400-byte figures (16.0–16.2) stay under cell 2's 17.4 on a quiet channel too: the responder here is the MT7612U, not cell 2's.
  - The 8812CU was not plugged in for the ch157 runs.
- **Verdict:** kill line 1 is not crossed by any of the three on a quiet channel (18.3–18.4 against 17.2, 7 % clear); kill line 2 is not crossed (+14 %). MCS3 stays (the operator's ruling above). A busy channel takes the margin: on ch36 at its busiest the 12 mode would not fit.

### 2026-11-27 cell B4: USB TX packing, `--usb-agg` (CV610 .142 RTL8733BU → RTL8812BU ground)
- **Setup:** camera .142 (RTL8733BU `0bda:f72b`, venc 0.93.0 720p94, `wbn_venc` FEC=auto), its `now_link` run from `/tmp` with the service's arguments ± `--usb-agg`; ground on this host, RTL8812BU `0bda:b812@5-1`; ch104, link 5743, −40 qdB both ends, near field. Commit `c7baaa2`.
- **Channel:** 8 s listens with the MT7612U, the link stopped: 0 foreign frames a second on ch104, 14 on ch149, 0 on ch157.
- **Probe first** (throwaway build, not committed): at each pop of a video frame the sender looked for another one already queued. Over 170 s: 61 % of ~1100 pops a second in the 8 mode (39–94 % per second), 66 % in the 12 mode (44–86 %).
- **Arms:** `tools/bench_usb_agg.sh`, 60 s each, the 12 mode off/on/off/on, then the 8 mode the same; a 50/s ping over the tunnel throughout. Reduced with `tools/bench_usb_agg_reduce.py` (`reduced.txt`):

  | Arm | video/s | frames per transfer | `now_link` ms/s | USB IRQ/s | venc held ms/s | lost | dup | damaged frames | RTT p50 / p99 ms |
  |---|---|---|---|---|---|---|---|---|---|
  | 12 off a | 1088 | 1.00 | 617 | 1377 | 353 | 0 | 3 | 0 | 4.8 / 10.0 |
  | 12 on a | 1099 | 1.52 | 528 | 996 | 28 | 6 | 7 | 5 | 5.0 / 9.7 |
  | 12 off b | 1099 | 1.00 | 636 | 1387 | 391 | 1 | 6 | 0 | 4.8 / 9.9 |
  | 12 on b | 1099 | 1.52 | 530 | 993 | 28 | 2 | 9 | 0 | 5.0 / 10.0 |
  | 8 off a | 1112 | 1.00 | 577 | 1404 | 256 | 2 | 12 | 0 | 4.4 / 9.3 |
  | 8 on a | 1112 | 1.48 | 513 | 1021 | 20 | 3 | 8 | 2 | 4.4 / 8.9 |
  | 8 off b | 1112 | 1.00 | 572 | 1403 | 208 | 5 | 14 | 4 | 4.3 / 9.6 |
  | 8 on b | 1114 | 1.48 | 506 | 1026 | 30 | 3 | 11 | 2 | 4.3 / 9.1 |

  - "lost" is the camera's receipt-judged loss (`tx.lost`); every damaged frame is one of those (gaps = missing packets = damaged frames in every arm). No queue expiry, no overflow, FEC off (auto, link up) in all arms. 2955–2959 ping replies in every arm.
- **Raw logs:** `bench/logs/2026-11-27-B4-probe/`, `…-B4-chscan/`, `…-B4/`.
- **Counterpart:**
  - Packing reaches 1.48–1.52 frames per transfer, not 3: what is queued behind a frame is usually one more.
  - `now_link` CPU −15.6 % in the 12 mode (626 → 529 ms/s), −11.3 % in the 8 mode (575 → 510); USB interrupts −28 %.
  - Without packing the sender is the bottleneck: venc is held back (D37) 208–391 ms of every second; with it, 20–30. venc's own CPU rises 2–4 % as it is held less. The datagram rate is the same (it is venc's).
  - Losses: 14 frames over the four on arms, 8 over the four off arms, from 260 000 frames a side; per arm the ranges overlap (on 2–6, off 0–5), so the sample cannot tell them apart. Duplicates are ordinary retry duplicates (3–14 per arm either way); a chip re-airing packed frames would show thousands. Retries in the 12 mode are 10–15 % higher with packing (154, 164 against 133, 141), not in the 8 mode.
  - Near field, one camera, one ground chip; the 8812EU and 8822C as packing senders are not tried here.
- **Verdict (as first written, wrong):** "no kill line crossed", pooling the two modes. Judged per mode as the cell is laid out, the 12 mode crossed it: both its off arms showed 0 damaged frames and arm 12 on a showed 5. Caught by the PR review; see the re-run below. The default is the operator's.
- **Ruled** (operator, 2026-11-27): on by default for the camera; as built, for a camera on an RTL8733B (the chip measured here, and the only one `now_link` can tell before devourer makes the device).

### 2026-11-27 cell B4, re-run: the 12 mode, four more pairs (after the review)
- **Why:** the first B4 verdict pooled the modes; per mode, the 12 mode's off arms (0 damaged) did not show what arm 12 on a did (5). Most losses in the first runs fell in an arm's first seconds (5–10 s after link-up), on and off alike; 12 on a had 4 in one second.
- **Setup:** as above (ch104, 0 foreign frames, .142 → RTL8812BU), `now_link` at commit `c6d6468` (review fixes: the gate keeps RTL8733B/8822B/8822E; one frame takes `send_packet`; a ground ignores the setting). `tools/bench_usb_agg.sh` now passes `--usb-agg on|off` explicitly and settles 15 s after link-up (5 s before). The ground ran the same build **with** `--usb-agg on`: 200 frames in 200 transfers over 5 s (a ground ignores it). The camera with no flag packed by default: 1.36 frames a transfer, 8–18 s after link-up, 8 mode. An MT7612U opened as a camera with `--usb-agg on` was refused at open with the D41 reason.
- **Arms** (`bench/logs/2026-11-27-B4b/reduced.txt`):

  | Arm | frames per transfer | `now_link` ms/s | USB IRQ/s | venc held ms/s | lost | dup | damaged | RTT p50 / p99 ms |
  |---|---|---|---|---|---|---|---|---|
  | 12 off c | 1.00 | 605 | 1389 | 316 | 1 | 9 | 0 | 4.8 / 9.8 |
  | 12 on c | 1.46 | 518 | 1022 | 28 | 2 | 3 | 0 | 5.0 / 9.5 |
  | 12 off d | 1.00 | 640 | 1389 | 379 | 9 | 15 | 8 | 4.8 / 9.8 |
  | 12 on d | 1.49 | 526 | 1007 | 27 | 4 | 12 | 1 | 5.0 / 9.6 |
  | 12 off e | 1.00 | 610 | 1390 | 316 | 2 | 17 | 1 | 4.8 / 9.3 |
  | 12 on e | 1.50 | 521 | 1004 | 31 | 2 | 6 | 0 | 5.1 / 10.2 |
  | 12 off f | 1.00 | 619 | 1390 | 333 | 2 | 13 | 1 | 4.8 / 9.9 |
  | 12 on f | 1.50 | 524 | 1004 | 30 | 2 | 8 | 1 | 5.1 / 9.4 |

- **Counterpart:**
  - Damaged frames, all six 12-mode arms a side: off 0, 0, 0, 8, 1, 1 (10); on 5, 0, 0, 1, 0, 1 (7). The first run's 5 is inside what the unpacked path shows. Lost: off 15, on 16.
  - `now_link` −15 % again (626 → 522 ms/s over the four pairs).
  - Control RTT p50 is 0.2 ms higher with packing in every 12-mode on arm (4.8 → 5.0–5.1; the 8 mode showed none): a control frame can wait behind one packed transfer (~0.25 ms). p99: on 9.4–10.2, off 9.3–10.0; one on arm is 0.2 ms over the highest off arm.
  - Retries were higher with packing in the first run (154, 164 against 133, 141) and lower in this one (129–139 against 166–215): no effect.
- **Verdict:** damaged frames and losses are within the unpacked arms' spread. The kill line on RTT p99 is crossed by one arm in six, by 0.2 ms, and p50 is +0.2 ms in the 12 mode: the latency cost the D41 rule names (one packed transfer), measured. The default stands or falls with the operator, who now has that number.

### 2026-11-27 cell B5: the camera's sender path (CV610 .142 RTL8733BU → RTL8812BU ground)
- **Why:** a Fable survey of the TX path ranked who reads venc's socket (two threads, two context switches per datagram), the TX report rate, the reader's lock hold and a per-frame allocation in `Adapter::send_batch`. The operator kept about 1000 datagrams/s (1400 B in the 8 mode, 2200 B in the 12): the FEC wants about 10 packets a frame at 100 fps, so bigger datagrams were not tried.
- **Setup:** ch104 (0 foreign frames, camera silent), 8 mode, 720p94, `--usb-agg` default (on). One experiment binary (branch `exp/sender-path`, not for merge) with switches, so all arms ran the same build: `WBN_X2` the sender reads venc's socket, `--tx-report 32`, `WBN_X5` the reader builds each datagram outside the lock, `WBN_X6` `send_batch` keeps its frame buffers. Four rounds of base / X2 / r32 / X5 / X6, 60 s each after 15 s of settling. Per-thread CPU from `/proc/PID/task/*/stat`. Logs: `bench/logs/2026-11-27-B5/reduced.txt`.
- **Arms** (ranges over the four arms of each group):

  | Arm | `now_link` ms/s | frames per transfer | venc context switches/s | damaged | RTT p50 / p99 ms |
  |---|---|---|---|---|---|
  | base | 504–509 | 1.47–1.48 | 1330–1356 | 5, 0, 0, 9 | 4.5 / 9.5–10.0 |
  | X2 (sender reads venc) | 404–419 | 1.82–1.83 | 709–719 | 3, 0, 1, 0 | 4.5 / 9.2–9.7 |
  | r32 (one report in 32) | 466–482 | 1.40–1.46 | 1340–1416 | 2, 0, 3, 0 | 4.3–4.5 / 9.2–9.7 |
  | X5 (lock hold) | 492–510 | 1.42–1.47 | 1307–1379 | 1, 0, 1, 0 | 4.4–4.5 / 9.8–10.3 |
  | X6 (kept buffers) | 489–501 | 1.42–1.46 | 1323–1401 | 5, 0, 2, 2 | 4.4–4.5 / 9.5–9.9 |

- **Counterpart:**
  - X2: the reader thread falls from 116 to 5 ms/s; venc's own CPU from ~550 to ~532 ms/s, as it wakes half as often. Frames gather while a send runs, so transfers carry more.
  - **Correction:** venc's held time read 25 → 4 ms/s with X2. That was the experiment counting differently (only while the queue was still full after a send), not a gain. D42 counted from a look that ends full to the next look (B7).
  - X6: all four arms below all four base arms, about −8 ms/s. A microbenchmark on the CV610 gives 6.0 → 4.7 µs per 1424-byte frame (1.4 ms/s at 1100 frames/s); the rest is likely fewer calls into musl's malloc, not shown.
  - X5: no change in CPU or context switches. Dropped.
  - The sender spends about 435 ms of each second inside the synchronous USB send (385 with X2): the case for asynchronous TX in devourer, deferred by the operator.
  - All of X2, r32 and X6, three pairs against base: `now_link` 375–390 against 504–507. One of those arms had 7 damaged frames with 8 lost (its pair's base: 1).
- **Verdict:** the operator took X2 (D42) and X6, deferred async TX, and asked that the report rate be measured against what the reports are used for (cell B6).

### 2026-11-28 cell B6: the TX report rate against the health rules, and devourer's event lines
- **Why:** the reports feed two health reasons (`include/now/health.h`): `retries` (airings per frame above 1.5) and `chip_drops` (any retry-limit or lifetime drop). B5 found one in 32 saves CPU; the question was what it costs those reasons. The camera's log also held devourer's own JSON lines: one per packed USB transfer and one per TX report, flushed each, about 750 writes a second. `now_link` never turned devourer's event sink off, and nobody reads it (the service discards stdout).
- **Setup:** as B5, ch104, X2 and X6 on in every arm, stdout to `/dev/null` as the service has it. Cost: report 1 in 8 or 1 in 32, devourer's events on or off (`WBN_NOEV`), three interleaved rounds, then four more pairs of 1 in 8 on/off after the first events-off group crossed a kill line. Accuracy: one 150 s run with a report on every frame, each logged (`WBN_TXRLOG`), and two ground scans (D31: the ground listens off-channel ~3.75 s, an RF blank by design); `b6acc.py` replays the log at strides 8 and 32, every phase, against stride 1. Logs: `bench/logs/2026-11-28-B6/`.
- **Cost** (`now_link` ms/s, RX thread ms/s, damaged frames):

  | Arm | arms | `now_link` | RX thread | damaged | RTT p99 ms |
  |---|---|---|---|---|---|
  | 1 in 8, events on | 7 | 386–403 | 125–128 | 0, 2, 1, 1, 7, 0, 8 | 8.7–10.2 |
  | 1 in 8, events off | 7 | 363–375 | 118–120 | 5, 9, 0, 1, 0, 0, 2 | 8.6–9.8 |
  | 1 in 32, events on | 3 | 361–379 | 103–104 | 1, 1, 1 | 8.6–9.6 |
  | 1 in 32, events off | 3 | 342–356 | 99–102 | 1, 1, 0 | 8.1–9.7 |

  Damaged frames come with frames lost on air in both events groups (lost 0–10 on, 0–13 off); 19 against 17 over seven arms a side.
- **Accuracy** (camera health with every frame reported as the reference):
  - Healthy seconds (140): neither stride raised a false `retries` or `chip_drops`. Airings error per second, p99: 0.10 at 1 in 8, 0.30 at 1 in 32 (margin to 1.5: 0.47).
  - The two blanks (4 seconds where the reasons fired): `retries` caught in 100 % of the phases at 1 in 8, 98 % at 1 in 32 (the miss: the second the link went down, 3 reports); `chip_drops` in 100 % at both (over 10 drops a second).
  - Seconds with one drop (4): `chip_drops` caught 12 % at 1 in 8, 3 % at 1 in 32, as sampling gives. The receipts count each of those frames lost either way (below the 1 % loss rule).
  - Not measured: a partial fade with airings near 1.5. At 1 in 32 the mean rests on about 33 frames a second instead of 130, so `retries` would flicker more near the line. Needs the attenuator or a hand on an antenna.
- **Verdict:** devourer's events off: −26 ms/s, no effect on the air. One report in 32 saves about 20 ms/s more (the RX thread) and loses nothing on blanks or healthy seconds; it weakens `chip_drops` for isolated drops and `retries` near its threshold. **Ruling (operator, 2026-11-28): one in 8 stays** until a partial-fade test shows the reasons hold at 1 in 32.

### 2026-11-28 cell B7: D42 as built, against main (CV610 .142 RTL8733BU → RTL8812BU ground)
- **Setup:** as B5 (ch104, 8 mode, 720p94, `--usb-agg` default, one report in 8). Two CV610 builds, no switches: main `a6bd326` and branch `exp/d42-sender-reads-video` (D42, kept TX buffers, devourer's events off); the ground ran this branch. Three interleaved pairs, 60 s each after 15 s of settling. Logs: `bench/logs/2026-11-28-B7/reduced.txt`.
- **Arms:**

  | Arm | frames per transfer | `now_link` ms/s | `now_link` ctx switches/s | venc ctx switches/s | venc ms/s | held ms/s | lost | dup | damaged | RTT p50 / p99 ms |
  |---|---|---|---|---|---|---|---|---|---|---|
  | main a | 1.37 | 485 | 3569 | 1394 | 553 | 16 | 4 | 8 | 3 | 4.4 / 9.7 |
  | D42 a | 1.72 | 360 | 2261 | 739 | 531 | 22 | 1 | 6 | 1 | 4.4 / 9.5 |
  | main b | 1.36 | 483 | 3552 | 1380 | 554 | 18 | 7 | 11 | 4 | 4.3 / 9.3 |
  | D42 b | 1.72 | 362 | 2251 | 731 | 537 | 23 | 4 | 27 | 1 | 4.3 / 8.8 |
  | main c | 1.40 | 498 | 3540 | 1364 | 556 | 16 | 2 | 6 | 2 | 4.4 / 9.8 |
  | D42 c | 1.71 | 360 | 2265 | 734 | 531 | 20 | 3 | 4 | 1 | 4.4 / 9.2 |

- **Counterpart:**
  - `now_link` −25 % (489 → 361 ms/s), venc −21 ms/s; the context switches fall by a third (`now_link`) and by half (venc).
  - Damaged frames 3, 4, 2 on main against 1, 1, 1; RTT p99 within main's.
  - `dup` (the ground's receiver discarding a copy it already had: a retry whose ACK was lost) read 27 in D42 b, against 6–11 on main. A duplicate never reaches the video output (the frame counter removes it, WIRE §7); the other two D42 arms read 6 and 4. On air, not in the change: D42 does not touch what is sent or retried.
  - Held time 16–18 → 20–23 ms/s: the same rule (a look that ends with the queue full, to the next look), now measured by the sender around its own sends rather than by the reader's poll. Not a cost on the air: frames per transfer and video rate are unchanged or better.
- **Verdict (8 mode only):** no kill line crossed. B8 read a 12-mode loss that B9–B12 showed was not D42's.

### 2026-11-28 cell B8: D42 in the 12 mode and under congestion (CV610 .142 RTL8733BU → RTL8812BU ground)
- **Why:** B5–B7 ran in the 8 mode only, and the D37 hold barely engaged (held 16–23 ms/s).
- **Setup:** ch104, the 12 mode (2200 B, MCS4), 720p94, `--usb-agg` default, one report in 8; main `a6bd326` against `exp/d42-sender-reads-video` (`7b435b6`), 60 s arms after 15 s of settling. Pinning the rate low (`--home 2`) did not congest the link: the 8 mode keeps up at MCS2, and the 12 mode's floor is MCS3. Congestion came from venc instead: `wbn_venc` stopped and venc's bitrate set live (`/api/v1/live/set`, not saved) to 20 or 30 Mbit/s, then put back. venc runs with `allowUnixEncoderStall` off (frame drop on stall), as this camera flies. Logs: `bench/logs/2026-11-28-B8/reduced-*.txt`.
- **12 mode at the link's rate**, seven pairs (main first in a–c, D42 first in d–g):

  | | main | D42 |
  |---|---|---|
  | damaged frames per arm | 1, 1, 0, 0, 0, 0, 0 (2 in ~40 700) | 4, 1, 5, 1, 3, 0, 5 (19 in ~40 700) |
  | `now_link` ms/s | 493–504 | 393–406 |
  | frames per transfer | 1.40–1.45 | 1.79–1.80 |
  | control RTT p50 / p99 ms | 4.8–5.0 / 9.7–10.8 | 5.0–5.1 / 10.0–11.1 |

- **Congestion**, three pairs at each rate:

  | | 20 Mbit/s main | 20 Mbit/s D42 | 30 Mbit/s main | 30 Mbit/s D42 |
  |---|---|---|---|---|
  | `now_link` ms/s | 647–654 | 480–484 | 598–605 | 419–438 |
  | held ms/s | 293–331 | 198–242 | 876–884 | 1000 |
  | seconds with `host_drops` | 0 | 0 | 60, 60, 60 | 60, 60, 60 |
  | frames delivered (60 s) | ~5790 | ~5790 | 3739–3767 | 3841–3853 |
  | damaged frames | 1, 0, 0 | 1, 1, 0 | 14, 18, 22 | 5, 9, 7 |
  | control RTT p50 / p99 ms | 8.9–9.2 / 13.9–14.4 | 8.4–8.6 / 13.3–14.7 | 10.5–10.6 / 15.4–15.6 | 10.9–11.0 / 15.7–16.7 |

- **Counterpart:**
  - The 12-mode loss held with the order reversed; the chip's retries are already inside it, and with `FEC=auto` there is no parity once the link is up.
  - Saturated, D42 delivers 2.5 % more frames with fewer damaged, and its control RTT is about 0.4 ms higher at p50 (every D42 arm over main's p99).
  - The `host_drops` rule reads the same on both builds: never at 20 Mbit/s, every second at 30.
  - Best guess, not shown: D42 fills transfers fuller (1.8 frames against 1.4), and three 2200-byte frames in one transfer cost losses on air in the 12 mode. B7's 8 mode showed the opposite (3 damaged against 9).
- **Verdict (wrong, kept):** a kill line crossed in the 12 mode, seven pairs. D42 is held out (operator, 2026-11-28) until its cause is found. devourer's events off and the kept TX buffers do not change the air and go in.
- **Correction (B9–B12):** the same D42 code, re-run in B12, damaged fewer frames than main. Losses in the 12 mode come in episodes, about one a minute in every build, and how deep an episode goes decides an arm's count; seven arms a side did not even that out.

### 2026-11-28 cells B9–B12: the cause of B8's 12-mode loss (CV610 .142 RTL8733BU → RTL8812BU ground)
- **Setup:** as B8, the 12 mode at the link's rate, 60 s arms in rotated order. "cut" is this PR (main's sender, devourer's events off, kept TX buffers). B11 and B12 used throwaway builds that read one setting from the environment (`WBN_ACK_US`, `WBN_AGG_MAX`), never committed. Logs: `bench/logs/2026-11-28-B9` to `-B12`, `reduced.txt` in each.
- **B9, packing (3 rounds):** damaged per arm: main 1, 0, 0; cut 0, 4, 6; main with packing off 1, 2, 6; D42 with packing off 0, 1, 0. Cut packs as main does (1.40–1.42 frames per transfer), so fuller packing alone does not explain cut's arms.
- **B10, devourer's events (cut, `-v` against none, 5 pairs):** with `-v` 0, 9, 2, 0, 0 damaged, 547–572 ms/s, 1.56–1.65 frames per transfer; without 0, 0, 1, 1, 0, 484–512 ms/s, 1.36–1.41. Events off is not what loses frames.
- **B11, ACK timeout (D22; cut, 3 rounds):**

  | ACK timeout | damaged per arm | control RTT p50 / p99 ms |
  |---|---|---|
  | 64 µs | 2, 5, 0 | 4.9–5.0 / 9.7–10.4 |
  | 96 µs | 2, 1, 0 | 4.8–4.9 / 10.2–11.3 |
  | 128 µs | 2, 0, 0 | 4.9–5.0 / 9.8–10.0 |
  | 192 µs | 6, 0, 0 | 4.9 / 9.9–10.1 |

  No trend and no cost; D22 stays at 64 µs.
- **B12, packing cap (D42 at 3 and at 2 frames per transfer, and main; 4 rounds):**

  | | D42 cap 3 | D42 cap 2 | main |
  |---|---|---|---|
  | damaged per arm | 0, 2, 0, 0 | 1, 0, 1, 6 | 5, 0, 1, 0 |
  | frames per transfer | 1.80–1.81 | 1.59–1.60 | 1.41–1.46 |
  | `now_link` ms/s | 407–412 | 421–427 | 499–521 |
  | control RTT p50 / p99 ms | 5.1–5.2 / 10.2–10.6 | 5.1–5.2 / 10.4–10.7 | 4.9–5.0 / 9.6–11.0 |

- **All of the day's 12-mode arms, by build:** loss episodes (lost frames no more than 3 s apart) per arm: main 0.93 (14 arms), D42 1.00 (11), cut 1.09 (11), cut with `-v` 1.20 (5), packing off 0.67–1.00 (3 each). Every build has them; what differs from arm to arm is how many frames an episode takes.
- **Counterpart:** these episodes are the chip's retry limit (B8: the ground's receipts count them and nothing on the camera fails), with a retry burst in the same seconds (up to 50 retries in a second against a median of 2). Their cause, the 12 mode's longer frames meeting something on ch104 or the link itself, is not shown.
- **Verdict:** D42 does not lose frames in the 12 mode; B8's crossing was the episodes falling unevenly. What remains is D42's control RTT, 0.1–0.3 ms higher at p50 in every 12-mode arm, and its CPU saving (about 95 ms/s, −19 %). D42 goes back in (operator, 2026-11-28).

### 2026-11-28 cell B13: the range mode, D44 (CV610 .142 RTL8733BU → MT7612U ground)
- **Setup:** .142 with venc 0.94.0 and its IMX662 plugin, and this branch's `now_link`, `wbn_venc`, page and settings CGI, all bind-mounted over the image's. The ground was this branch's x86 `now_link` on an MT7612U (`0e8d:7612@1-3`), −40 qdB, link 5743 on ch104, home MCS4, `--tun-udp` (now-studio's ground held `wbn0`). now-studio's own ground (main `ba87d01`, RTL8733BU) was on the same link through most of the run, so two grounds answered. Raw logs: the session scratchpad (`ground-d44*.ndjson`).
- **Switching:** from the ground's health page (`POST /mode?kbps=4000`), venc ran IMX662 mode 6, 4000 kbit/s, 900-byte datagrams with FEC on within 3 s (one venc restart). Back to 8 from the camera's page: mode 5, 94 fps, 1400 bytes, FEC off within 3 s. venc's saved config held mode 6 and 4000 kbit/s in the range mode, so its restart kept the live fields.
- **60 s arms:**

  | | 8 mode | range |
  |---|---|---|
  | venc fps (ISP interrupt gap) | 94 (10.6 ms) | 50 (20.0 ms) |
  | datagrams a frame (parity) | 11.3 (0) | 14.3 (2.4) |
  | camera transport drops | 0 | 0 |
  | frame end (`frameEndLatencyUs`) | 11.9 ms | 11.2 ms |
  | ground: up / video rate / lost | 60/60 s / MCS4 / 36 | 60/60 s / MCS1 / 0 |
  | channel busy, the ground's view | 32 % | 41 % |

- **RC (5 s at 250 Hz through `--tun-udp`):** in the range mode, 1228 sent through the slot (MCS0), 1203 on the camera's `wbn0`; in the 8 mode (MCS1), 1228 and 1206.
- **The ground follows:** restarted with the camera in the range mode, it reported the 4000 mode and MCS1 from its first second.
- **A video preset in the range mode** (`sensor.mode=5`, as the page sets it) was back on mode 6 within 6 s. **Leaving the mode while venc was stopped:** venc came back on mode 6 and was on mode 5 2.5 s later.
- **Cap while down (D7 as amended):** with the camera moved to an empty channel (link down) and switched to the range mode from its page, venc was at 4000 kbit/s, 900 bytes, mode 6 and FEC on within 2 s, from a saved 8000 and mode 5.
- **An older ground:** now-studio's `ba87d01` ground kept the link up with the camera in the range mode (near field, with this ground off).
- **Counterpart:** no on-air capture: no adapter here had a kernel monitor driver, and `now_bench` counts only frames it delivers, so the per-frame rates (receipts at MCS1, RC at MCS0) rest on the unit tests and the ground's own reports. Near field only, so the range itself is not measured. Two grounds answered for most of the run. The air share is not measured either; "channel busy" includes both grounds and foreign frames.
- **Verdict:** the range mode works end to end on the CV610: one switch from either end gives 50 fps, 14.3 datagrams a frame with FEC on, no drops, and both ends at MCS1. The range gain and the air share are still to be measured outdoors.

### 2026-12-04 Maruko STBC: the integrated RTL8812AU's second chain (Maruko .239 → x86 RTL8812AU, RTL8812BU)
- **Setup:** the Maruko (SSC378QE, integrated RTL8812AU `0bda:8812`) on the builder lean image, ch48. devourer `txdemo` arms on the camera, MCS4, about 200 B, 3900 frames each, every frame counted by `rxdemo` on an x86 RTL8812AU; the arms are told apart by payload length.
- **One boot (19:47–21:27 UTC):** MCS4/STBC decoded **0 %**, repeated in both orders, at the lowest power and at the default. Plain MCS4 90–96 %. Path select (BB 0x80C): the first chain alone decoded, the second alone 0, both 0. The second chain arrived 6–9 dB weaker. A USB RTL8812AU sending STBC (ch56, the Maruko as receiver): 95.5–95.8 %.
- **The next boot:** the same `txdemo` binary, MCS4/STBC **95.6 %**, plain 95.9 %; both chains within 3 dB. A devourer change that keeps TX out of the IQK block after calibration (BB 0xc94/0xe94 bit 0, not shipped) gave 96.8 %; on the bad boot it had rescued STBC (91–95 %).
- **now_link on the next boot** (now-studio RTL8812BU ground, 30 s deltas):

  | camera | ground STBC frames | video sent | lost | FEC failed |
  |---|---|---|---|---|
  | no flag | 32569 | 30477 | 308 | 36 |
  | `--no-stbc` (bundle conf) | 0 | 30614 | 390 | 60 |

- **Not reproduced on demand:** the bad state lasted one whole boot and did not come back after the reboot; how often a boot is bad is not known.
- **Verdict:** this board's second TX chain can come up unable to send STBC that anything decodes, and stays so until a reboot, while plain frames (the first chain) are fine. The Maruko bundle sends without STBC (D26 as amended).


### 2026-12-06 #87 A1: saturated goodput at the auto ladder's steps (RTL8812BU ×2 → MT7612U)
- **Why:** issue #87 (a proposal, nothing ruled) puts an `auto` mode on a ladder of (MCS, bitrate, datagram) steps. A1 measures each step's air share instead of scaling it from §3: the step's bitrate ÷ the saturated goodput at the step's rate and size.
- **Adapters:**
  - senders: RTL8812BU `0bda:b812@8-1` and RTL8812BU `0bda:b812@2-1` (both USB3), with `--tx-report`;
  - one fixed responder for every run: MT7612U `0e8d:7612@5-1` (ground only, D10).
  - The 8733BU, 8812EU and 8812CU were not on the host. **This is one sender chip type, two units.**
  - ch157, 20 MHz, 20 s senders and 25 s responder. The build is PR #88's head `750bd2e` (`now_bench --mcs 1..5`, otherwise main `dc4c5ac`).
  - Power: responder −64 qdB, sender −28 qdB (`@8-1`) and +4 qdB (`@2-1`, which sits further away). The responder heard the senders at −37.9 to −40.5 dBm and the senders heard its receipts at −30.9 to −41.7 dBm. One power-setting run per unit is kept in `setup/` (same rate at −41.5 and −46.3 dBm).
- **Channel:** 8 s listens with the MT7612U: ch157 had 0 foreign frames a second (all 8 s), ch36 had 68–351 (about 140 mean). During the 36 runs the responder counted 0–0.1 foreign frames a second.
- **Raw logs:** `bench/logs/2026-12-06-87a1-chscan/`, `…-87a1-8812bu8-mt7612u/` and `…-87a1-8812bu2-mt7612u/`, three runs per arm (`r0-*` sender, `r1-*` responder). `reduced.txt` in each holds one row per run, from `tools/summarize.py` plus the per-second minimum and maximum.
- **Numbers**, Mbit/s delivered by the sender's receipts, recounted from the per-second lines (`tools/summarize.py`), three runs per unit:

  | Arm | `@8-1` | `@2-1` | Airings per frame | Worst chain | Step's bitrate | Air share | 18 Mbit/s would need |
  |---|---|---|---|---|---|---|---|
  | MCS1, 900 B | 8.58, 8.59, 8.59 | 8.59, 8.58, 8.59 | 1.001–1.002 | 1 | 4 000 | 46.6 % | — (over 100 %) |
  | MCS2, 1400 B | 13.24, 13.29, 13.26 | 13.28, 13.29, 13.28 | 1.001–1.002 | 3 | 6 000 | 45.1–45.3 % | — |
  | MCS3, 1400 B | 16.18, 16.16, 16.16 | 16.16, 16.16, 16.17 | 1.001 | 2 | 8 000 | 49.4–49.5 % | — |
  | MCS4, 2200 B | 24.63, 24.64, 24.67 | 24.66, 24.63, 24.67 | 1.001–1.002 | 4 | 12 000 | 48.6–48.7 % | 73.0–73.1 % |
  | MCS5, 2200 B | ≥ 29.41, 29.32, 29.34 | ≥ 29.44, 29.42, 29.39 | 1.001–1.004 | 4 | 16 000 | at most 54.3–54.6 % | at most 61.1–61.4 % |
  | MCS5, 3000 B | ≥ 33.09, 33.04, 33.10 | ≥ 33.06, 33.10, 33.13 | 1.002–1.004 | 2 | 16 000 | at most 48.3–48.4 % | at most 54.3–54.5 % |

  - **Which runs are bound by the air.** MCS1–3 are: the chip expired 718–2056 frames a second at the 68 ms lifetime. MCS4 at 2200 is too, but only just: 40–43 expired a second of 1442 offered. The MCS5 arms expired **none**, so the sender's send call (`sat` sends as fast as it returns, p50 0.57–0.69 ms) may have set the rate, not the air. Their goodput is "at least" and their share "at most".
  - The two units agree within 0.1 Mbit/s on every arm. Per-second extremes over all 36 runs are within 1.02 Mbit/s of each run's mean.
  - The responder's own windows agree with the sender's receipts within 4.3 % (worst on MCS2 and MCS3, where it reads lower); the verdicts below hold on either count.
  - No retry drops; every frame went at its set rate. devourer logged 18 failed register reads (`LIBUSB_ERROR_PIPE`, a DIG tick skipped each time) on `@8-1` and none on `@2-1`. `@2-1` retried its firmware download once at bring-up of MCS3 run 2 (`DLFW: FW ready check failed`), and that run matches its neighbours.
  - The 18 Mbit/s column is arithmetic on the same runs (operator, 2026-12-06: 18 Mbit/s is the top of a ladder where MCS and bitrate rise together, not a cap on every step).
- **Counterpart:**
  - One sender chip type (two units), one responder, near field, one quiet channel. B1 showed the responder moves MCS3 by about 1 Mbit/s and a channel with about 150 foreign frames a second adds 2–8 points of air.
  - Every MCS5 figure is a floor on what MCS5 carries, so its share is a ceiling.
  - The share counts bytes. venc's FEC parity is inside its bitrate target (operator, 2026-12-06), so parity bytes are counted. venc's datagrams are smaller than the step's standard size, though: B13's 715 datagrams a second at 4 Mbit/s average about 700 bytes, not 900. Each datagram carries about 0.3 ms of fixed air (§3), so the range mode's real share at MCS1 is about 51 %. It is 46.6 % counted by bytes, and at most 60 % if each datagram cost a full 900-byte slot (715 of the 1193 a second MCS1 carries). The other steps have no measured datagram rate at 50 fps; B2's 12-mode datagrams were p50 1149 bytes against 2200.
  - The RC slot (MCS0), receipts and the tunnel add to every step (§3: about 6 %, under 1 % and up to 12 %).
- **Verdict against A1's line** (pass: at most 55 % on at least three sender chips; kill: over 70 % on a quiet channel):
  - **No step is killed.** The highest is MCS5 at 2200 bytes, at most 54.6 %.
  - **No step can pass yet:** every step is at or under 55 % from one chip type. MCS1–4 sit at 45–50 %; MCS5 at 3000 bytes is at most 48.4 %; MCS5 at 2200 bytes is at most 54.6 %, 0.4 points from the pass line.
  - MCS1 counted by datagrams instead of bytes (about 51 %, at most 60 %) can cross 55 % but not 70 %.
  - 18 Mbit/s: MCS4 at 2200 bytes would cross the kill line (73 %); MCS5 at 3000 bytes stays under the pass line (at most 54.5 %), and MCS5 at 2200 bytes does not (at most 61.4 %).
- **Rerun at 12 datagrams a frame** (same day, same rig). The operator set the target to 12 datagrams a frame at 50 fps, which replaces the 1000-a-second figure. Each rung's size is its bitrate ÷ 50 ÷ 12: 600 full-size datagrams a second at every rung. `@2-1` read −43.6 dBm at +4 qdB this time, so it ran at +16 qdB (−40.1 to −40.8 dBm); the +4 run is in `setup/`. Raw logs `…-87a1-12dg-8812bu8-mt7612u/` and `…-87a1-12dg-8812bu2-mt7612u/`, with `reduced.txt`.

  | Arm | `@8-1` | `@2-1` | Expired a second | Step's bitrate | Air share | Ceiling at 55 % | Before (size, share) |
  |---|---|---|---|---|---|---|---|
  | MCS1, 833 B | 8.37, 8.37, 8.37 | 8.38, 8.39, 8.40 | about 1990 | 4 000 | 47.6–47.8 % | 4.6 | 900 B, 46.6 % |
  | MCS2, 1250 B | 12.66, 12.66, 12.65 | 12.68, 12.68, 12.66 | about 1085 | 6 000 | 47.3–47.4 % | 7.0 | 1400 B, 45.1–45.3 % |
  | MCS3, 1667 B | 17.16, 17.18, 17.16 | 17.20, 17.17, 17.22 | about 565 | 8 000 | 46.5–46.6 % | 9.4 | 1400 B, 49.4–49.5 % |
  | MCS4, 2500 B | ≥ 25.54, 25.51, 25.50 | ≥ 25.57, 25.55, 25.60 | 0 | 12 000 | at most 46.9–47.1 % | at least 14.0 | 2200 B, 48.6–48.7 % |
  | MCS5, 3750 B | ≥ 35.51, 35.53, 35.57 | ≥ 35.69, 35.60, 35.63 | 0 | 18 000 | at most 50.4–50.7 % | at least 19.5 | 3000 B, at most 54.3–54.5 % |

  - MCS4 at 2500 bytes now expires nothing, like MCS5, so both are floors on goodput and ceilings on share. 3750 bytes, under the 3800-byte `kMaxPayload`, ran clean.
  - Airings per frame 1.001–1.006, worst chain 3. The responder's windows agree with the receipts within 5.0 % (again MCS3 reads lowest). 0–0.1 foreign frames a second. devourer logged 17 failed register reads on `@8-1` (8 runs), none on `@2-1`.
  - Smaller datagrams cost air: MCS1 and MCS2 lose 2–5 % of goodput going down to 833 and 1250 bytes; MCS3–5 gain going up.
  - **Verdict:** no step is killed; every rung is at most 50.7 % on one chip type, so none passes yet. The top rung, 18 Mbit/s at MCS5, fits with about 4 points to spare under the pass line, where at 3000 bytes it had 0.5.
- **Docs:** §3's range-mode air (an estimate, 51–56 %) now gives this measured figure, and §3's 2200-byte counterpart names the 8812BU's MCS4 and MCS5 rates. No D row is touched; the ladder and its caps are the operator's.

### 2026-12-06 #87 A2: the top two rungs on the camera (CV610 .142 RTL8733BU → MT7612U and RTL8812BU)
- **Why:** #87 A2 checks that the camera carries the ladder's top two rungs at 50 fps without damage, control delay or CPU trouble. It ran with the rungs the operator set on 2026-12-06 (12 000 kbit/s at 2500 bytes on MCS4, 18 000 at 3750 on MCS5, from 12 datagrams a frame), not #87's first 16 000 at 3000 and 12 000 at 2200.
- **Build:** a bench-only `now_link`, branch `bench/87-a2` (`c4ff4d3`, never to merge). Its `kModes` holds the five rungs as modes (8000/MCS3, 12000/MCS4, 4000/MCS1, 6000/MCS2, 18000/MCS5), with receipts, control and blind video at MCS1 on every rung. Camera: `now_link.cv610` (md5 `f86dc4cb`) run from `/tmp`, with its state copied to `/tmp/wbn-state`, so the installed binary and the stored state were never touched. Ground: the same commit, x86.
- **Camera:** venc 50 fps (sensor mode 6, 1080p50 fast readout, encoded 1280×720; the ISP interrupt gap read 19 990 µs), FEC on, GOP 2 s. `S97wbn-venc` was stopped and venc set by hand through `/api/v1/live/set`; the rung was switched with a camera-local `POST :8093/mode?kbps=`. RTL8733BU `0bda:f72b` at +16 qdB (it reads only about −38 dBm at the MT7612U even there), ch104 from its state, link 5743, `--tun`.
- **Grounds:** this host, one at a time. MT7612U `0e8d:7612@5-1` at −40 qdB, then RTL8812BU `0bda:b812@8-1` at −28 qdB, each with the camera's key, `--tun` and `--video-out udp://127.0.0.1:5600`.
- **Per run (60 s):** `tcpdump` of the video output, reduced with `tools/rtpcap.py`; `ping -D -i 0.02` to 10.5.0.1 through the tunnel; `tools/bench_size_arm.py` for the camera's CPU and both ends' `/health`. Three runs per arm.
- **Raw logs:** `bench/logs/2026-12-06-87a2/`: `<ground>-m<MCS>-<n>.{pcap,ping.txt,arm.txt}`, `arms.ndjson`, `ground-*.ndjson`, `a2-cam.ndjson`, and `reduced.txt` (one row per run).
- **Numbers**, three runs per cell:

  | Arm | Datagrams a second | Damaged frames | Chip expiries | fps | Control p99 per run (pooled), ms | `now_link` CPU, ms/s | Ground RSSI | Air busy |
  |---|---|---|---|---|---|---|---|---|
  | MT7612U, MCS4 12 000 / 2500 | 826–827 | 0 | 0 | 50.0 | 9.8, 10.1, 9.8 (9.9) | 253–255 | −38.4 to −40.2 | 42 % |
  | MT7612U, MCS5 18 000 / 3750 | 732 | 0 | 0 | 50.0 | 9.5, 9.0, 9.1 (9.3) | 259–261 | −38.2 to −38.3 | 38 % |
  | 8812BU, MCS5 18 000 / 3750 | 731–735 | 0 | 0 | 50.0 | 9.2, 9.1, 9.4 (9.2) | 259–261 | −36.3 to −36.8 | 32 % |
  | 8812BU, MCS4 12 000 / 2500 | 522–554 | 0 | 0 | 50.0 | 7.5, 7.5, 7.0 (7.4) | 215–223 | −36.9 to −37.1 | 23 % |

  - No sequence gaps in any run. 1 ping lost in 4 of 12 runs (each about 2900 sent); the camera's chip lost 2 frames in all, both on the 8812BU. Retry share 0.13–0.18 %.
  - The stream holds no IRAP keyframes (`rtpcap` keyframes 0), so "keyframe tails" reads as chip expiries: 0 of every frame.
  - venc's CPU was 347–384 ms/s, and the camera's `in.held_ms` 10–56 ms a second.
  - At MCS5 the datagrams average 2381 bytes at p50 (p90 3342, max 3762); at MCS4 2026 (p90 2324). venc sends about 16.5 datagrams a frame at MCS4 and 14.6 at MCS5, parity included, against the 12 the size targets.
- **Counterpart:**
  - **The 8812BU's MCS4 arm ran on a lighter picture.** The camera faces a screen in a dark room. Those three runs carried 522–554 datagrams a second against 826 for the same settings on the MT7612U (26 050 source packets against 39 708 in 62 s), so venc ran well under its cap and the arm's control and CPU figures flatter it. The other three arms ran at the cap. A test pattern put up to fix it opened off the operator's view and was dropped.
  - One camera, near field, one channel (ch104 was 23–42 % busy, mostly this link), one static scene. The 8733BU was the only camera radio.
  - Control p99 runs close to its 10 ms line on the busier arms: B2's 12 mode on the same channel read 9.9.
- **Verdict against A2's kill line** (keyframe tails expiring in more than 1 % of keyframes, control p99 over 10 ms, `now_link` CPU over 700 ms/s, venc not holding 50 fps):
  - **No arm is killed.** 0 chip expiries; `now_link` at most 261 ms/s; 50.0 fps in every run.
  - **Control is the close one.** Arm-pooled p99 is 9.9 ms on the MT7612U at MCS4; one of its runs read 10.1. MCS5's arms are 9.2–9.3.
- **Docs:** none. The operator ruled the ladder on 2026-12-07 (#87); its D row comes with phase B.

### 2026-12-13 #95 with venc #301: the datagram follows the parity percent (CV610 .142)

- **Why:** waybeam-now #95 sizes the datagram in auto and the range mode as cap / 50 / 8 × 1.25 / (12 (1 + p)), floor 700, ceiling 3780, with p venc's new `outgoing.fecPercent` (snokvist/waybeam_venc #301, 0.96.24). This checks the sizes on the camera.
- **Setup:** CV610 .142 with venc #301 `ae4bea2` (0.96.24, contract 0.48.0) and `wbn_venc` from `a8d637e` (main `80d3650` + #96 `1a63ce8` + #95 `b80bbbe`). The camera's own `now_link` (main `6db464c`) for this cell. Ground MT7612U `0e8d:7612@5-1`, `now_link` from `a8d637e`, ch104, default power. The percent was set on venc with `/api/v1/set`, and venc's `outgoing.maxPayloadSize` read once a second until it changed.
- **Raw logs:** `bench/logs/2026-12-13-venc301/t5-*.ndjson` (driver `tools/pctfollow.py` beside them).
- **Numbers** (bytes; seconds from the set to the read-back):

  | Where | 25 % | 33 % | 50 % |
  |---|---|---|---|
  | auto, rung 1 (link down, cap 4000) | 833 (9.3 s) | 783 (4.3 s) | 700, the floor (9.3 s) |
  | auto, rung 2 (cap 6000) | 1250 | 1175 | 1042 |
  | auto, rung 3 held (cap 8000) | 1667 (0.5 s) | 1566 (8.1 s) | 1389 (9.4 s) |
  | auto, rung 4 held (cap 12000) | 2500 (0.9 s) | 2350 (7.6 s) | 2083 (8.3 s) |
  | auto, rung 5 held (cap 18000) | 3750 (0.5 s) | 3524 (8.1 s) | 3125 (8.2 s) |
  | range mode (`POST /mode?kbps=4000`) | 833 (9.4 s) | 783 (10.6 s) | — |
  | venc 0.96.13 (no `fecPercent`: 404), rung 1 | 833 | — | — |

  - Every value is the PR's formula, rounded half up. Each change arrived within one 10 s read-back of `wbn_venc`.
  - Rung 2 is where the camera held with the ground near field: this cell ran the camera's installed `now_link` (main `6db464c`, whose `rung` lines carry no reason), and it never climbed past rung 2 at −47 dBm with no loss. The driver waited for rung 5's sizes, so the rung 2 times were not taken (all arrived within 25 s). Rung 5 at 25 % is from the smoke, with the combined `now_link`.
  - **Rungs 3–5 held (added the same day):** a bench-only `now_link` for the camera (`bench/rung-hold-2026-12-13`, never pushed: `NOW_BENCH_TOP_RUNG=N` stops auto's climb at rung N; unset, `auto_rule_test` passes 127/127) on top of the combined build, one 80 s run per rung with the MT7612U ground near field. Auto climbed and held the rung (rung 3 in 9 s, 4 in 11 s, 5 in 20 s), with no step down during the percents (each run's `rung` lines: probes, ups and one failed probe on rung 5's climb). The datagram, the venc bitrate (8000/12000/18000) and the percent read back as set. Raw logs: `bench/logs/2026-12-13-auto-trial/hold/` (driver `tools/rungrun.py`, the ceiling as `rung-hold-ceiling.diff`). The rung 4 run overlapped an `rs_bench` run on the camera's CPU; it held all the same.
  - Video datagrams a frame at 25 % (the combined smoke below, mostly rung 5, the ground's `--video-out`): 6–16, mode 12 (982 of 2956 frames), 11 next (897).
- **Counterpart:** rungs 3–5 were held by a bench-only ceiling, not by the link's own choice; everything after the climb (statement, `wbn_venc`, venc) is the shipped path. The read-back times are wbn_venc's 10 s poll. The ground forwards no parity, so the 12p parity datagrams a frame were not counted. These runs had `wbn_venc` writing the bitrate before the payload; #95 now writes the payload first (`6b86a4a`). On the CV610, a climb 1 → 5 and 25/33/50 % at rung 5 read back 3750/3524/3125 after that change, the same as before. venc's split (#301) takes a measured parity cost over the payload estimate, and at about 12 datagrams a frame one parity costs about 11 %, under any percent tested, so the order makes no difference in auto mode. It matters only in the first 16 frames after a restart.
- **Verdict:** the sizes match the PR's formula on every rung and at 25, 33 and 50 %, and an older venc gets the old sizes.

### 2026-12-13 air at the 50 % parity sizes (RTL8812BU → MT7612U)

- **Why:** D46's 2026-12-13 counterpart: a higher parity percent sends smaller datagrams, more fixed air per byte, unmeasured. This repeats A1 (2026-12-06, PR #89) at the lowest and top rungs for 25 % and 50 %. The range mode at 25 % has rung 1's size and rate, so the MCS1 arms stand for it.
- **Adapters:** sender RTL8812BU `0bda:b812@7-1`, `--tx-report`, −4 qdB; responder MT7612U `0e8d:7612@5-1`, −64 qdB. ch157: 0 foreign frames in an 8 s listen. `now_bench` from PR #88's head `750bd2e` (for `--mcs 1`), 20 s sender, 25 s responder, three rounds with the arms interleaved (the order reversed in rounds 2 and 3). The responder heard the sender at −38.6 to −39.9 dBm.
- **Power:** set by RSSI. −28 qdB read −45.7 dBm; +16 read −35.3 dBm with 1.20 airings at MCS5; −4 read −39.7 dBm, the A1 level. Those runs are in `setup/`.
- **Raw logs:** `bench/logs/2026-12-13-t6-air/` (`r0-*` sender, `r1-*` responder, `reduced.txt`, driver `tools/a1run.py`).
- **Numbers** (kbit/s delivered by the sender's receipts, `tools/summarize.py`; share = rung bitrate ÷ that):

  | Arm | Size | Goodput, 3 runs | Airings | Share |
  |---|---|---|---|---|
  | MCS1, 25 % | 833 B | 8369, 8352, 8287 | 1.002–1.005 | 47.8–48.3 % |
  | MCS1, 50 % | 700 B | 7873, 7863, 7852 | 1.002–1.003 | 50.8–50.9 % |
  | MCS5, 25 % | 3750 B | ≥ 30081, 29367, 31329 | 1.133–1.208 | at most 57.5–61.3 % |
  | MCS5, 50 % | 3125 B | ≥ 28567, 29742, 28491 | 1.132–1.181 | at most 60.5–63.2 % |

  - MCS1 is bound by the air (the chip expired about 34 000–40 000 frames a run). MCS5 expired 0–16, so its goodput is "at least" and its share "at most".
- **Counterpart:** one sender unit, one responder, near field, a quiet channel. MCS5 today ran at 1.13–1.21 airings against A1's 1.00, about 10 points of share worse at 3750 B (A1: at most 50.7 %), at the same RSSI and with no foreign frames. The cause is not found, and it applies to both percents alike. Only the 25 % arm, run in the same session, is the control.
- **Verdict:** under the 70 % air guard (§3) on every arm. 50 % costs about 3 points at MCS1 and about 2 at MCS5, where the runs overlap.

### 2026-12-13 auto: #96 with #95 against main, smoke, Deck walks and blanks (CV610 .142 RTL8733BU → RTL8812CU Deck, MT7612U)

- **Why:** the hardware trial of #96 (D46 amended 2026-12-13: `why` on every rung line, the fast return after a blip) together with #95, as one change, against main.
- **Builds:** main `80d3650`; #96 alone `1a63ce8`; combined `a8d637e` (#96, then #95; the only conflict, the D46 row, resolved by keeping #96's row and appending #95's sentence). The camera `now_link` of #96 and combined is the same binary (md5 `853beba`): #95 changes only `wbn_venc`. So the arms compare **main against combined**. Ground `now_link` from the same commit as the camera in each arm. Every arm ran venc #301 at its default 25 % (the same wire as 0.96.13, per venc's own trial) and #95's `wbn_venc`, whose auto sizes at 25 % are main's. `ctest -L now` 24/24; no warnings outside `third_party/`.
- **Review (one independent agent, before the runs):** no bug that invalidates the trial; the merge is faithful. Findings, with fixes:
  - `wbn_venc` wrote the bitrate before the payload (the counterpart in the #95 entry above). Fixed in #95 (`6b86a4a`): the payload goes first.
  - A timed-out percent read was taken as an old venc, so the 25 % size was written for up to 10 s. Fixed in #95 (`e6b88ad`, `4fca106`): only venc's `not_found` counts as an old venc; no answer, or `paused`, retries within a second.
  - `include/now/statement.h:19` names `venc_auto_payload` (the function is `venc_frame_payload`), and `now_rungs[].payload` is no longer read.
  - D46 says a return probe still running when the return lapses "fails as an ordinary probe". The code also treats one that passes as ordinary, and the header's "counts as" is the accurate wording.
  - No holes found in the fast return.
- **Camera `now_link`:** run by hand from `/tmp` with S96 stopped, stdout (the `rung` lines) to a file, the shipped arguments; the service restarted after each phase.
- **Smoke (combined, 60 s, Deck ground near field, −39 dBm):** every `rung` line parses with `why`, `link_up`, the counts, `holdoff_ms` and `return`; the climb 1→5 in about 12 s; venc at 18000 kbit/s and 3750 B. Video gaps and the one damaged frame all fall in the first 10 ms of the capture (link start); after that, 0 over 59 s.
- **Walks (Steam Deck ground, RTL8812CU `0bda:c812`, bus-port not recorded, default power; the operator walked about 30 m indoors through walls to the picture's edge and back, 180 s each, main and combined alternating; walk 2 was restarted at the operator's call, its partial logs kept as `aborted-*`):**

  | Walk | Build | Link up (s of 194) | Rung changes/min | Average rung | Damaged frames | Fast return |
  |---|---|---|---|---|---|---|
  | 1 | main | 170 | 6.5 | 2.36 | 414 | — |
  | 2 | combined | 150 | 6.5 | 2.23 | 166 | 1 (severe 4→1; its probe failed at once) |
  | 3 | main | 158 | 7.4 | 2.55 | 214 | — |
  | 4 | combined | 141 | 4.6 | 1.91 | 426 | 0 |

  - The fade steps down one rung a window (5→4→3→2→1 by `loss`) far more often than it drops two at once, so the return rarely starts. From the edge back to rung 5: 9–10 s on main, 10–15 s on combined.
  - The walk-to-walk spread (damaged frames 166–426, link up 141–170 s) is larger than any difference between the builds.
  - `rx.rssi` is a slow average: it read −76 dBm with the camera back on rung 5, and moved 0.3 dB in 10 s with the link down. Walks were timed by the receipts, not by it.
- **Bench (MT7612U ground `0e8d:7612@5-1` near field, ch104, one run per build, main then combined, 185 s each):** at 20 s the ground muted (`--mute-usr1`) for 2, 5 and 2 s, 25 s apart; from 95 s the camera set its own power to −127 qdB (`POST /txpwr`) for 1, 3 and 1 s, then back to −52. Every blank took the camera 5→1 (`link_down`). Seconds from the blank's end to rung 5 again (the ground's per-second rung):

  | Blank | main | combined |
  |---|---|---|
  | 2 s | 11 | 4 |
  | 5 s | 11 | 7 (one return probe failed at 4→5) |
  | 2 s | 21 | 4 |

  - 0 damaged frames and 0 sequence gaps in both runs (a blank mutes receipts; video still arrives, blind). Combined delivered 101 134 video datagrams against main's 96 183.
  - **The fades forced nothing:** rung 5 held through all three, with no `rung` line. At this distance the CV610 at −127 qdB keeps the link (the A4 note in #92).
  - Raw logs: `bench/logs/2026-12-13-auto-trial/{smoke,walk*,bench}/`; drivers and reducers in `tools/` beside them (`walkarm.py`, `walkcap.py`, `walkred.py`, `autoarm.py`, `benchred.py`); damaged frames by `tools/rtpcap.py`.
- **Probes on combined, every log pooled (smoke, walks 2 and 4, bench):** return probes 13, failed 2 (one the walk's severe drop, one the bench's 5 s blank); normal probes 33, failed 2.
- **Counterpart:** one run per build on the bench, with no alternation and no repeats. Blanks only; no deep fade with the link up (power could not force one). T1 steady and T4 periodic blips were not run (the operator capped the bench at 10 minutes). The walks are four, with route and pace by hand.
- **Verdict:**
  - **Fast return on blanks: works.** Back at the top in 4–7 s against main's 11–21 s, with no damaged frame on either.
  - **§9 row's checks:** no rung collapsed after a return (each held about 20 s, to the next blank), and the walks show no extra rung changes a minute (combined 6.5 and 4.6 against main's 6.5 and 7.4). A return probe failed 2 of 13 times against 2 of 33 for a normal climb. That points toward the row's first failure, but rests on 2 events each, one a fade that outlasted the return, so the row is left as it is and the question goes to the operator.
  - **#96's open questions are not answered:** a failed fast probe in a gradual recovery needs a real deep fade (distance or an attenuator); one-rung steps and the 10 s window need T4.

### 2026-12-14 auto at 100 fps: the stream's shape, FEC and the camera's cost (CV610 .142 RTL8733BU → RTL8812BU)

- **Why:** the operator's trial of auto at 100 fps, 720p, on every rung, chosen by a `wbn_venc` setting (`AUTO_FPS="100"`, `--auto-fps 100`: auto without the 50 fps hold, the same datagram). The question: what 6 video datagrams a frame instead of 12 does to venc's FEC, the air, the timing and the camera.
- **Builds:** `wbn_venc` from `feature/auto-100fps` `58e2691`. `now_link` on both ends from the same commit with two bench-only changes, never merged (`tools/bench-only.diff`, `tools/bench_shadow.h` beside the logs): the 2026-12-13 `NOW_BENCH_TOP_RUNG` ceiling, and on the ground `NOW_BENCH_SHADOW=1`, six shadow copies of the FEC filter fed the delivered video-stream datagrams through a synthetic loss each (none, 1 % and 3 % independent, bursts of 2, 3 and 4 datagrams started once in 400), their output counted and thrown away. venc 0.96.33 on the camera, set to its 1080p100 sensor mode 3 and `video0.fps` 100 for the trial (it was mode 5, 94 fps; put back after), 1280x720, 6 slices, FEC on.
- **Adapters:** camera CV610 .142, RTL8733BU `0bda:f72b`, −4 qdB. Ground RTL8812BU `0bda:b812@8-1`, −16 qdB. ch104: 0 foreign frames in an 8 s listen. The ground heard the camera at −33.8 to −37.7 dBm, the camera the ground at −36.6 to −40.2.
- **Arms:** a shape is a frame rate and venc's parity percent: 50 fps is `wbn_venc` as shipped (the hold), 100 fps is `--auto-fps 100`. One run holds one rung (or the blind rung: the ground started with `--mute`) and puts the shapes on air one after the other, 40 s each between two snapshots of both ends' counters and the camera's CPU ticks, `--video-out` recorded.
- **Raw logs:** `bench/logs/2026-12-14-auto100/` (`r1-*`, `r3-*`, `blind-*`; `reduced.txt` and `reduced.json` from `tools/red100.py`; drivers `tools/arm100.py` and, for rounds 1–2, `tools/arm100-rounds1-2.py`; the failed first run in `failed-mt7612u/`, the power pilots in `pilot/`).
- **An arm counts only straight after a venc restart.** After any live write of the bitrate, the payload size or the parity percent, this venc ran the encoder below the share it uses after a restart: 0.71 of it at 100 fps (4692 against 6579 kbit/s of video on rung 3; 0.71 again at 33 % and 50 % on both rungs) and 0.49 at 50 fps on the pinned mode (2023 against 3364 on rung 1, 3995 against 6661 on rung 3). The cause is venc's and was found after the trial (the last bullet of the next entry). The arms below are the ones measured straight after a restart (a sensor-mode pin or its undoing), and are marked where one is not.
- **The shape** (video only, from `--video-out`; parity from the ground's filter; span is a frame's first datagram to its last at the ground):

  | Rung | Shape | Video datagrams a frame (range) | Parity a frame | Datagrams a second | Video kbit/s | Span p50 / p99 ms | `now_link` CPU ms/s | venc CPU ms/s | Camera busy | Air busy at the ground |
  |---|---|---|---|---|---|---|---|---|---|---|
  | 1 | 50 fps, 25 % | 12.64 (10–16) | 2.67 | 816 | 3364 | 9.4 / 13.6 | 196 | 351 | 19 % | 39 % |
  | 1 | 100 fps, 25 % | 7.15 (6–11) | 1.35 | 900 | 3322 | 6.4 / 10.5 | 323 | 533 | 36 % | 39 % |
  | 1 | 100 fps, 25 %, again | 7.10 (6–11) | 1.34 | 894 | 3320 | 6.3 / 10.2 | 339 | 548 | 38 % | 41 % |
  | 3 | 50 fps, 25 % | 12.65 (10–16) | 2.65 | 815 | 6661 | 9.4 / 13.5 | 205 | 372 | 22 % | 39 % |
  | 3 | 100 fps, 25 % | 6.83 (6–11) | 1.34 | 868 | 6579 | 6.2 / 10.6 | 323 | 570 | 37 % | 37 % |
  | 3 | 100 fps, 50 % | 7.09 (6–11) | 2.66 | 1025 | 5499 | 6.2 / 10.4 | 351 | 577 | 42 % | 39 % |
  | blind | 50 fps, 50 % | 12.46 (5–17) | 5.16 | 934 | 2782 | 7.7 / 12.1 | 209 | 326 | 19 % | 40 % |

  - 100 fps arrived as 100.0 fps in every arm; no datagram expired on the host or the chip in any arm, and video waited for the radio 13–87 ms of each second (50 fps: 37–40).
  - Six a frame is the floor: 32–54 % of 100 fps frames were six, the rest seven to eleven, so 100 fps at 25 % sent 6–10 % more datagrams a second than 50 fps, not the same number.
  - With the link up nothing was damaged in any arm (0 gaps), and at most 8 blocks a 40 s arm were rebuilt.
- **FEC under synthetic loss** (the shadow filters; bad frames a minute, damaged or missing):

  | Rung | Shape | 1 % independent | 3 % independent | Bursts of 2 | Bursts of 3 | Bursts of 4 |
  |---|---|---|---|---|---|---|
  | 1 | 50 fps, 25 % | 0 | 8 | 1 | 41 | 89 |
  | 1 | 100 fps, 25 % | 8 | 108 | 70 | 117 | 106 |
  | 1 | 100 fps, 25 %, again | 15 | 75 | 64 | 127 | 126 |
  | 3 | 50 fps, 25 % | 0 | 13 | 6 | 36 | 84 |
  | 3 | 100 fps, 25 % | 11 | 89 | 66 | 110 | 100 |
  | 3 | 100 fps, 50 % | 0 | 0 | 6 | 34 | 99 |

  - A 100 fps frame is 10 ms of picture against 20, but intra refresh makes a break last as long either way.
- **FEC under real loss** (the blind rung: MCS1, no retries; of the blocks that lost a datagram, those the filter could not rebuild):

  | Shape | Video + parity a frame | Datagrams lost | Rebuilt / failed | Failed |
  |---|---|---|---|---|
  | 50 fps, 50 % | 12.5 + 5.2 | 1.36 % | 392 / 2 | 0.5 % |
  | 50 fps, 25 % | 12.9 + 2.7 | 0.49 % | 88 / 12 | 12 % |
  | 100 fps, 50 % (not after a restart) | 6.3 + 2.3 | 1.76 %, 2.07 % | 374 / 46, 416 / 67 | 11 %, 14 % |
  | 100 fps, 33 % (not after a restart) | 6.3 + 1.4 | 2.43 %, 2.57 % | 361 / 125, 396 / 141 | 26 %, 26 % |
  | 100 fps, 25 % | 7.3 + 1.3 | 0.61 % | 90 / 42 | 32 % |

- **A smaller payload for more parity at 25 %** (operator, during the trial: about 1000 datagrams a second): not measured. On rung 1 venc took 666 bytes (80 % of 833) and refused 541 and 416. The 666-byte arm was written live, so it ran at 0.71 of the encoder's share (2332 kbit/s): the slices shrank under the payload, and it gave 6.80 video and 1.26 parity a frame, no more than before. The rung 3 arms were not reached (the operator needed the adapter).
- **Counterpart:**
  - One 40 s run per arm, two for 100 fps at 25 % on rung 1; near field, a bench scene nobody moved.
  - Rungs 4 and 5 were not measured, so the largest frames, MCS4–5 air and the drain slack at the top are open. MCS5 could not be held today: its probes drew 21–27 % retries, and with the MT7612U `0e8d:7612@5-1` as ground the camera did not climb past rung 2 (MCS2 probes 8–20 % retried at −54.5 dBm, MCS3 21–26 % at −42 dBm, ch104 quiet). On 2026-12-13 the same pair held rung 5. The cause is not found.
  - The synthetic loss is not the air's: it drops datagrams by count, after delivery. The blind rung's loss is real but not matched between arms (0.49 to 2.57 %), and its 100 fps arms at 33 and 50 % ran on the reduced encoder share.
  - Rung 1 has no 100 fps arm at 50 % after a restart, so the 50 % row is rung 3's alone.
  - `now_link`'s CPU rose 65–70 % for 6–10 % more datagrams: it follows the reader's wake-ups (329 a second at 50 fps, 612–627 at 100). For scale, the 8 mode at 720p94 measured 524 ms/s (B2).
  - The walks were not run.
- **Verdict:**
  - **100 fps runs on rungs 1 and 3**: full frame rate, nothing expired, air busy as at 50 fps (37–41 % against 39 %), and a frame's last datagram about 3 ms after its first sooner (6.2–6.4 ms against 9.4).
  - **At 25 % parity its FEC is much weaker**: 1.34 parity a frame against 2.65, about ten times the bad frames under 1–3 % independent loss and bursts of 2, and 32 % against 12 % of hit blocks lost on the blind rung.
  - **At 50 % it matches 50 fps at 25 %** on rung 3 (2.66 parity a frame; bad frames a minute 0, 0, 6, 34, 99 against 0, 13, 6, 36, 84), for 17 % less video (5499 against 6661 kbit/s) and 26 % more datagrams a second (1025 against 815).
  - **The camera pays**: `now_link` 196–205 → 323–351 ms/s, venc 351–372 → 531–577, busy 19–22 % → 36–42 %.
  - **Found on the way, and larger than the trial:** venc 0.96.33's encoder share after a live write (above). Auto steps rungs with live writes, so a camera in today's 50 fps auto runs below the rung's video bitrate after its first step. It did on 2026-12-13 too (venc 0.96.24; the bench runs' `--video-out`, recounted per second against the ground's rung, the seconds a rung had held for 3 s): 1971 kbit/s of video on rung 1, 3959 and 4010 on rung 3 and 6106 on rung 4, 0.60–0.62 of the 3277, 6554 and 9830 the rung allows (4–5 s each, on the climb), and 11731 and 11710 on rung 5, 0.80 of 14746 (102 and 132 s). So that day's sizes and air on rungs 3–5 were measured with the encoder short of its share.

### 2026-12-14 auto at 100 fps, the floor at MCS2: 6, 10 and 12 video datagrams a frame on rung 2 (CV610 .142 RTL8733BU → MT7612U)

- **Why:** the operator's answer to the entry above: no MCS1 rung at 100 fps, and a smaller datagram so a frame is 10–12 video datagrams again and 25 % parity is as many datagrams as at 50 fps. Rung 2 (MCS2, 6000 kbit/s) would be the floor: the smallest datagrams and the most air. venc's `maxPayloadSize` floor is 576 bytes (`VENC_OUTPUT_PAYLOAD_MIN_BYTES`, from the venc session), which rung 1's 417 bytes would break and rung 2's 625 does not.
- **Setup:** as the entry above, but the ground is the MT7612U `0e8d:7612@5-1` at default power (the operator needed the RTL8812BUs) and the camera at 0 qdB, ch104; the ground heard the camera at −39.9 dBm, the camera the ground at −33.6 to −34.4. `NOW_BENCH_TOP_RUNG=2`. A payload other than `wbn_venc`'s was written by hand with `wbn_venc` stopped. **Every arm was measured after a venc restart that saved its values** (a persisting set of the sensor mode it already had), so none ran on a live write's encoder share: video read 4958–5025 kbit/s at 25 % and 4136 at 50 %, the formula's 4915 and 4096.
- **Raw logs:** `bench/logs/2026-12-14-auto100/r2-n6-*` (driver `tools/arm100.py`, round 6).
- **Numbers** (one 40 s arm each; link up, 0.12–0.18 % retried, nothing lost, nothing expired, 0 gaps):

  | Shape | Datagram | Video datagrams a frame (range) | Parity a frame | Datagrams a second | Video kbit/s | Span p50 / p99 ms | Held for the radio ms/s | `now_link` CPU ms/s | Camera busy | Air busy at the ground |
  |---|---|---|---|---|---|---|---|---|---|---|
  | 50 fps, 25 % | 1250 B | 12.65 (10–15) | 2.67 | 816 | 4994 | 9.2 / 13.4 | 31 | 213 | 19 % | 42 % |
  | 100 fps, 25 % | 1250 B | 7.25 (6–11) | 1.34 | 910 | 4958 | 6.3 / 10.6 | 17 | 336 | 33 % | 43 % |
  | 100 fps, 25 % | 750 B | 11.19 (9–14) | 2.27 | 1397 | 5008 | 6.9 / 11.2 | 104 | 370 | 37 % | 48 % |
  | 100 fps, 25 % | 625 B | 12.63 (10–16) | 2.61 | 1574 | 5025 | 7.1 / 11.3 | 151 | 381 | 41 % | 50 % |
  | 100 fps, 50 % | 1042 B | 7.19 (6–11) | 2.75 | 1044 | 4136 | 6.2 / 10.1 | 82 | 358 | 35 % | 44 % |

  Bad frames a minute under the synthetic losses (the shadow filters):

  | Shape | 1 % independent | 3 % independent | Bursts of 2 | Bursts of 3 | Bursts of 4 |
  |---|---|---|---|---|---|
  | 50 fps, 25 %, 1250 B | 0 | 8 | 0 | 34 | 76 |
  | 100 fps, 25 %, 1250 B | 15 | 91 | 71 | 121 | 127 |
  | 100 fps, 25 %, 750 B | 3 | 21 | 3 | 104 | 177 |
  | 100 fps, 25 %, 625 B | 0 | 22 | 1 | 70 | 208 |
  | 100 fps, 50 %, 1042 B | 1 | 10 | 0 | 26 | 98 |

- **Counterpart:**
  - One arm each, one rung, near field, a still scene, and the MT7612U ground that would not climb past this rung today.
  - The bursts drop by count: three 625-byte datagrams are a shorter hole in time than three of 1250 bytes, so the burst columns are unfair to the small datagrams, and no arm had a real loss.
  - Air busy is the ground's own figure, not A1's share of a saturated sender; the 2026-12-06 and 2026-12-13 shares for these rungs were higher than it reads (at most 50.7–61.3 %). Eight points more here does not say where 1574 datagrams a second lands against the 70 % guard on rungs 3–5; the RC slot and the tunnel come on top.
  - Video waited for the radio 151 ms of each second at 625 bytes against 31 at 50 fps. Nothing expired, but the hold (D37) is that much closer.
  - Blind video was not run in this shape.
- **Verdict:**
  - **12 a frame at 100 fps gives 50 fps's parity at 25 %** (2.61 a frame against 2.67) with the full video bitrate, and stands like 50 fps under independent loss and bursts of 2 (0, 22, 1 bad frames a minute against 0, 8, 0).
  - **It costs** 93 % more datagrams a second than 50 fps (1574 against 816), 8 points of air at the ground, five times the wait for the radio, and `now_link` at 381 ms/s against 213 (but only 13 % over 100 fps at 6 a frame: the frame rate costs the CPU, not the datagram count).
  - **10 a frame (750 B)** is between: 2.27 parity, 1397 a second, 48 % air.
  - **50 % parity at 6–7 a frame** is the other way to the same parity (2.75): 1044 a second and 44 % air, for 17 % less video (4136 against 4994 kbit/s).
- **venc's bitrate after a live write** (the entry above), after the venc session's probe (`probe/` beside the logs: `/proc/umap/rc` before and after one live `video0.bitrate`): the configured bitrate stays right; the SDK's rate controller restarts with `ip_ratio` 9 at 100 fps and 7 at 50 fps where it was 0, and its instant bitrate falls 3984 → 2761 and 3922 → 2420 kbit/s. With intra refresh no I frame comes to use that share. The venc session found the cause on this camera: the SDK's `rc_adv_param.clear_stats_after_set_attr` defaults to 1, so every `set_chn_attr` (any live bitrate, payload or parity-percent write) clears the rate controller's statistics. Its test build sets it to 0 at channel start and held the rate across live writes (its figures: 3089 kbit/s for a 3120 target, `ip_ratio` 0; 1909 without). The live write is the same code in 0.96.24, so this is not new. The fix is venc's (its PR, 0.96.36); it is not measured at the ground yet.

### 2026-12-14 auto at 100 fps as built: venc's fix at the ground, the shape held on the rung 2 floor, and blind video at MCS2 (CV610 .142 RTL8733BU → MT7612U)

- **Why:** the operator's rulings on the two entries above (10 video datagrams a frame, the floor at rung 2, blind video at MCS2, after venc's fix), built on `feature/auto-100fps` (`b6f1f3e`: `now_link --auto-floor 2`, `wbn_venc --auto-fps 100` sizing for 10 a frame), and venc's fix for the live-write bitrate (OpenIPC/waybeam #205, 0.96.36, `293a908`) put on the camera for the run. Three questions: does the fix hold at the ground, does the shipped path give the shape, and what does blind video at MCS2 cost.
- **Setup:** ground MT7612U `0e8d:7612@5-1`, default power; camera at 0 qdB, ch104 (0 foreign frames in an 8 s listen); the ground heard the camera at −42 dBm, the camera the ground at −33.4. Both ends the bench build of `b6f1f3e` (the ceiling and the shadow filters of the entries above, `tools/bench-only.diff`). Each arm starts the camera's link and `wbn_venc` afresh, as the services would, `NOW_BENCH_TOP_RUNG` at the arm's own rung so it is held. **Each arm is measured after a live write and no restart since:** once settled, `video0.bitrate` is knocked 100 off the cap by hand and `wbn_venc` writes the cap back at its read-back (seen in its log), the same write as a rung step's. Then 40 s. Driver `tools/arm100b.py`.
- **The link was poor at MCS2 this evening:** 3.5–5.2 % of frames retried at MCS2 where 19:45 had 0.12–0.18 % on the same pair, place and power; MCS1 was clean (0.09–0.13 %). The first try, which let the camera climb from rung 1, did not hold rung 2 (MCS2 probes 3.3–18.8 % retried; `failed-live-old/`). Not explained: the SDR session at the desk only received, on 2.4 GHz; an ExpressLRS handset was on at the desk (2.4 GHz) and was not switched off to test.
- **Raw logs:** `bench/logs/2026-12-14-auto100/` `live-old-*`, `live-new-*`, `floor2-*`, `blindf-*` (and `cam-`, `wv-` with the same names); `reduced.txt`.
- **venc's fix** (rung 1, 4000 kbit/s, 25 %; the same arm on both builds; the formula allows 3277):

  | venc | 50 fps: video kbit/s | video + parity a frame | 100 fps (700 B): video kbit/s | video + parity a frame |
  |---|---|---|---|---|
  | 0.96.33 | 2027 | 8.51 + 1.62 | 2335 | 6.74 + 1.23 |
  | 0.96.36 | 3325 | 12.60 + 2.64 | 3331 | 8.76 + 1.59 |

- **The shape, held on the rung 2 floor** (MCS2, 6000 kbit/s; venc 0.96.36; the datagram is `wbn_venc`'s own; nothing lost, nothing expired, 0 gaps, no rung change in any arm):

  | Shape | Datagram | Video datagrams a frame (range) | Parity a frame | Datagrams a second | Video kbit/s | Retried | Span p50 / p99 ms | Held for the radio ms/s | `now_link` CPU ms/s | Camera busy | Air busy at the ground |
  |---|---|---|---|---|---|---|---|---|---|---|---|
  | 50 fps, 25 % | 1250 B | 12.73 (10–16) | 2.66 | 820 | 4998 | 5.23 % | 9.5 / 14.2 | 32 | 214 | 19 % | 45 % |
  | 100 fps, 25 % | 750 B | 11.05 (9–14) | 2.24 | 1379 | 5005 | 3.90 % | 6.9 / 11.1 | 101 | 375 | 39 % | 51 % |
  | 100 fps, 25 %, again | 750 B | 11.04 (9–14) | 2.24 | 1379 | 5008 | 3.94 % | 6.9 / 11.0 | 105 | 370 | 47 % | 51 % |
  | 100 fps, 50 % | 700 B | 10.42 (8–13) | 4.08 | 1501 | 4177 | 3.54 % | 6.1 / 10.4 | 184 | 385 | 43 % | 52 % |

  Bad frames a minute under the synthetic losses (the shadow filters):

  | Shape | 1 % independent | 3 % independent | Bursts of 2 | Bursts of 3 | Bursts of 4 |
  |---|---|---|---|---|---|
  | 50 fps, 25 % | 2 | 9 | 0 | 26 | 80 |
  | 100 fps, 25 % | 4 | 28 | 10 | 130 | 167 |
  | 100 fps, 25 %, again | 3 | 31 | 6 | 116 | 190 |
  | 100 fps, 50 % | 0 | 1 | 0 | 3 | 29 |

- **Blind video** (the ground muted, so no ACKs and no retries; the arms alternate, two each; 25 %):

  | Shape | Rate, cap, datagram | Video + parity a frame | Video kbit/s | Datagrams lost | Blocks rebuilt / failed | Damaged frames a minute |
  |---|---|---|---|---|---|---|
  | 50 fps, no floor (shipped) | MCS1, 4000, 833 B | 12.54 + 2.61, 12.57 + 2.63 | 3322, 3321 | 0.05 %, 0.05 % | 14 / 0, 11 / 0 | 0, 0 |
  | 100 fps, floor 2 | MCS2, 6000, 750 B | 11.08 + 2.15, 11.08 + 2.15 | 4982, 4981 | 4.09 %, 4.17 % | 1632 / 78, 1685 / 80 | 121, 119 |

- **Counterpart:**
  - One run of each, rungs 1 and 2 only, near field, a still scene. Rungs 3–5 at about 1400 datagrams a second this ground would not hold: they are the next entry, on an RTL8812BU.
  - The MCS2 link was poor, so the floor arms carry 3.5–5 % retries the 19:45 run did not (its 750 B arm: 0.13 % retried, 104 ms/s held, 48 % air). The held time and the air here are that link's as well as the shape's.
  - The blind arms differ in rate on purpose, but the 4.1 % at MCS2 is this evening's link on this ground. On a ground that carried MCS2 cleanly the two lost about alike and the 100 fps shape still left more damaged frames (the next entry). It is one place and one evening.
  - The shadows' bursts drop by count, which is unfair to the smaller datagram (the entry above).
  - The 50 fps arm on the floor is a bench construct (a held rung 2), not a shipped setting.
  - The fix was read at the ground on rung 1 and 2 only; the camera has its 0.96.33 binary back.
- **Verdict:**
  - **venc's fix holds at the ground:** after a live write the video is 3325 and 3331 kbit/s for 3277 allowed, against 2027 and 2335 before; on rung 2, 4998–5008 for 4915. With it `wbn_venc`'s size gives the frames it is sized for at both frame rates.
  - **The built path gives the ruled shape:** 11.05 video and 2.24 parity datagrams a frame at the full video bitrate, twice the same, for 68 % more datagrams a second than 50 fps (1379 against 820), 6 points of air, three times the wait for the radio and `now_link` at 370–375 ms/s against 214.
  - **Its FEC is between 6 a frame and 50 fps, not equal to 50 fps:** 28–31 bad frames a minute at 3 % independent loss against 9, and 6–10 against 0 under bursts of 2 (6 a frame: 91 and 71).
  - **The floor held rung 2 on a link the rule would not have climbed to:** nothing lost or expired at 3.5–5 % retries. That is the floor doing what was ruled, and also its cost: without the floor this camera sat on rung 1 at 0.1 % retries.
  - **Blind video at MCS2 lost 4.1 % of its datagrams where MCS1 lost 0.05 %,** and FEC left 119–121 damaged frames a minute (2 % of frames; 95 % of the hit blocks were rebuilt) against 0. On a link at the edge of MCS2 the MCS1 blind rung is what the ruling gives up.

### 2026-12-14 auto at 100 fps on rungs 3, 4 and 5, and blind video again on a clean link (CV610 .142 RTL8733BU → RTL8812BU)

- **Why:** the entry above left rungs 3–5 unmeasured at about 1400 datagrams a second (the MT7612U would not hold them) and its blind loss at MCS2 mixed the rate with a poor link. The operator: rungs 3–5 on an RTL8812BU when one is free, and blind video stays at MCS2.
- **Setup:** as the entry above (`tools/arm100b.py`, each arm measured after a live write, 40 s), with ground RTL8812BU `0bda:b812@2-1` at −16 qdB and the camera at −4 qdB, ch104. The ground heard the camera at −35 dBm, the camera the ground at −34 to −35. The camera's venc is 0.96.36 as installed (OpenIPC/waybeam master, `7db1994`). Each arm is held on its rung by the bench ceiling; the 50 fps arm is the link as shipped (no floor, climbing from rung 1), the 100 fps arm `--auto-floor 2` and `--auto-fps 100`.
- **Raw logs:** `bench/logs/2026-12-14-auto100/` `hi-*`, `blindbu-*` (and `cam-`, `wv-` with the same names); `reduced.txt`.
- **Rungs 3–5** (25 %; every arm reached its rung and ended on it; 0 gaps, nothing damaged, nothing expired):

  | Rung | Shape | Datagram | Video datagrams a frame (range) | Parity a frame | Datagrams a second | Video kbit/s | Retried | Lost (link frames) | Span p50 / p99 ms | Late max ms | Held for the radio ms/s | `now_link` CPU ms/s | Camera busy | Air busy at the ground |
  |---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
  | 3 | 50 fps | 1667 B | 12.70 (10–16) | 2.66 | 818 | 6609 | 0.37 % | 2 | 9.2 / 13.0 | 7.4 | 37 | 204 | 21 % | 38 % |
  | 3 | 100 fps | 1000 B | 11.38 (9–15) | 2.29 | 1417 | 6642 | 0.43 % | 2 | 6.9 / 11.1 | 9.1 | 121 | 377 | 42 % | 41 % |
  | 4 | 50 fps | 2500 B | 12.33 (8–20) | 2.66 | 801 | 9825 | 0.29 % | 1 | 9.0 / 13.0 | 9.0 | 62 | 211 | 25 % | 37 % |
  | 4 | 100 fps | 1500 B | 11.31 (10–14) | 2.29 | 1411 | 9906 | 0.27 % | 4 | 6.8 / 12.5 | 13.7 | 133 | 385 | 46 % | 40 % |
  | 5 | 50 fps | 3750 B | 13.10 (9–16) | 2.71 | 841 | 14938 | 0.43 % | 1 | 10.0 / 13.9 | 8.2 | 136 | 262 | 28 % | 41 % |
  | 5 | 100 fps | 2250 B | 11.21 (10–13) | 2.28 | 1399 | 14806 | 0.34 % | 0 | 6.7 / 11.1 | 13.1 | 100 | 403 | 47 % | 43 % |

  Bad frames a minute under the synthetic losses (the shadow filters):

  | Rung | Shape | 1 % independent | 3 % independent | Bursts of 2 | Bursts of 3 | Bursts of 4 |
  |---|---|---|---|---|---|---|
  | 3 | 50 fps | 0 | 11 | 0 | 32 | 74 |
  | 3 | 100 fps | 5 | 32 | 8 | 128 | 178 |
  | 4 | 50 fps | 0 | 12 | 2 | 22 | 92 |
  | 4 | 100 fps | 3 | 34 | 0 | 113 | 203 |
  | 5 | 50 fps | 0 | 6 | 1 | 32 | 76 |
  | 5 | 100 fps | 3 | 26 | 3 | 111 | 165 |

- **The floor on a climb:** the camera's `rung` lines show each 100 fps arm starting on rung 2 (the 50 fps arms on rung 1) and climbing 2, 3, 4, 5 by probe and up-step. In the rung 5 arm the first probe from rung 2 failed and the camera stayed on rung 2, then climbed.
- **Blind video on this ground** (the ground muted; the arms alternate, two each; 25 %):

  | Shape | Rate, cap, datagram | Video + parity a frame | Video kbit/s | Datagrams lost | Blocks rebuilt / failed | Damaged frames a minute |
  |---|---|---|---|---|---|---|
  | 50 fps, no floor (shipped) | MCS1, 4000, 833 B | 12.60 + 2.62, 12.80 + 2.67 | 3323, 3369 | 0.33 %, 0.25 % | 77 / 4, 60 / 1 | 6, 1 |
  | 100 fps, floor 2 | MCS2, 6000, 750 B | 11.19 + 2.26, 11.25 + 2.27 | 4998, 5001 | 0.47 %, 0.38 % | 145 / 18, 127 / 13 | 23, 19 |

- **Counterpart:**
  - One run of each arm, near field, a still scene, one evening. No walk, no moving scene, no fade: the rule's behaviour at 100 fps under real loss with the link up is still not measured (the link frames lost here are 0 to 4 an arm).
  - The air figure is the ground's own busy reading. The docs' air shares for these rungs (#87 A1, up to 50.7 %) were taken another way, so 43 % here is a comparison between the two shapes on one meter, not a margin against the 70 % guard.
  - The blind arms lost 0.25–0.47 %, a light loss. They say nothing about a link at the edge of MCS2, which is the entry above (4.1 % and 119–121 damaged frames a minute, on the MT7612U).
  - The shadows' bursts drop by count, which is unfair to the smaller datagram.
  - The 100 fps arms' latest frame is 9–14 ms late against 7–9 at 50 fps, and one blind 100 fps arm had a single frame 90 ms late.
- **Verdict:**
  - **The shape holds on every rung:** 11.2–11.4 video and 2.28–2.29 parity datagrams a frame at the rung's full video bitrate on rungs 3, 4 and 5, as on rung 2 (11.05 and 2.24).
  - **Its air is 2 to 3 points over 50 fps on each rung** (40–43 % against 37–41 %) for 1399–1417 datagrams a second against 801–841; nothing expired and nothing was damaged. The camera pays: `now_link` 377–403 ms/s against 204–262, the camera 42–47 % busy against 21–28 %, and three times the wait for the radio on rungs 3 and 4 (not on rung 5: 100 against 136).
  - **Its FEC stays behind 50 fps by the same amount on every rung:** 26–34 bad frames a minute at 3 % independent loss against 6–12, and about four times as many under bursts of 3.
  - **Blind at MCS2 on a clean link loses about as MCS1 does** (0.38–0.47 % against 0.25–0.33 %) **and still leaves more damaged frames** (19–23 a minute against 1–6; 9–11 % of the hit blocks failed against 2–5 %): fewer parity datagrams a frame, and twice the frames. The operator has ruled it stays at MCS2 (2026-12-14, after the entry above).

### 2026-12-18 an MT7612U ground at its own 34 µs and at 43, against a camera at 25 (CV610 .142 RTL8733BU → MT7612U)

- **Why:** D47's three 13 s arms against a camera at 34 had the MT7612U lose fewer receipts at 43 than at its own 34 (0.5 to 1.8 % against 2.0 to 6.8), and a second session's one arm against a camera at 25 read 5.6 % with no `--aifs`. The proposal was to set an MT7612U ground that is given no `--aifs` to the Realtek parts' 43.
- **Setup:** the camera on the trial build `b5ec8c9` with its default access (AIFS 25, no backoff, no wait), fixed 4 Mbit/s mode (MCS1, about 815 datagrams a second), channel 140, near field (it heard the ground at −30 to −32 dBm). Ground MT7612U `0e8d:7612@5-1` at chip-default power: the x86 build of `b5ec8c9`, and this branch with the proposal applied (its up line read `"aifs":43` with no flag). 26 s an arm, 719 to 761 receipts each, the waits taken in turn over about 25 minutes.
- **Receipts the camera lost:**

  | Ground's AIFS | Arms | Lost |
  |---|---|---|
  | 34 (no flag, or `--aifs 34`) | 6 | 1.1, 1.1, 1.3, 2.2, 2.8, 6.4 % |
  | 43 (`--aifs 43`, or the proposal with no flag) | 10 | 0.1, 0.6, 0.8, 1.1, 1.1, 1.2, 1.5, 5.1, 5.8, 7.6 % |
  | 148 | 3 | 0.0, 0.0, 0.8 % |
  | control: RTL8812BU `0bda:b812@2-1`, no flag (its own 43) | 1 | 1.1 % |

  No video was lost in any arm; video sent again was 0.0 to 0.4 %.
- **Raw logs:** `bench/logs/2026-12-18-mt7612u-aifs43/` (the driver `pcarm.sh` and the proposal as a patch beside them).
- **Counterpart:** one camera and one mode (MCS1; rung 5, where D47's arms ran, was not repeated), near field. Why an arm lands at 1 to 3 % or at 5 to 8 % is not known; a guess, not measured, is the phase of the ground's 25 ms receipts against the camera's 20 ms frames. The host's load moved between arms (load average 0.4 to 12, another session's jobs). The RTL8812BU has one arm.
- **Verdict:** 34 and 43 cannot be told apart here: either gives 1 to 3 % or 5 to 8 %. Only the long wait was clean in all of its arms. The proposal is dropped (operator, 2026-12-18); the patch is not in the tree.

### 2026-12-17 the return path cut: what a camera sends into silence, and the early link-down (CV610 .142 RTL8733BU → RTL8812BU, a silent MT7612U counting)

- **Why:** §5.5 said that declaring the link down slowly "costs little". The question was what a ground's video looks like in the second between its return path dying and the camera going blind (D23), and whether going blind sooner helps. Asked after a day of bench runs in which the camera's own chip reported 1.7 to 1.9 airings a frame while the receipts showed 0.5 % retried.
- **Builds:** the camera ran the trial tree `b5ec8c9` (#103's AUTO 60 with #104's D47 and D48 picked on top; camera `now_link` md5 `dc960165`), "old", and that tree with this branch's code applied (md5 `fe5778f2`), "new". Both grounds ran the x86 build of `b5ec8c9`. **This branch is cut from main `692d3ec` and its own build was not run on hardware:** the patch applies cleanly to both trees, and `ctest -L now` (24 of 24) ran on the branch.
- **Setup:** channel 140, near field. Ground A, RTL8812BU `0bda:b812@1-1`, `--aifs 148`, acknowledges and sends receipts (it heard the camera at −33 dBm). Ground B, MT7612U `0e8d:7612@5-1`, `--mute`: no ACK responder and no receipts, the same link id, so it hears what A hears (−39 dBm) and answers nothing; its `--video-out` goes to a logger that stamps every RTP packet. The camera at `TXPWR_QDB=-9`, the grounds at chip default. A is stopped by its `timeout` (SIGTERM; the process was gone 0.13 to 0.14 s later) after 18 s in the 4 Mbit/s mode and after 34 to 36 s in the autos (rung 5 reached); B runs 10 s longer. The camera's `/live` was polled at 14 to 25 Hz. T0 is the SIGTERM.
- **A frame is whole** when its video packets (PT 97) are consecutive, end in the marker, and follow the frame before without a gap. Late is its last packet's arrival against its RTP timestamp, zeroed on the earliest frame of the 7.5 s before T0. "Full rate again" is the first of 10 whole frames in a row at the frame interval, none over 30 ms late.
- **Result:**

  | Mode | Build | Link down at | Frames due until then | Whole | Broken | Latest whole frame | Full rate again |
  |---|---|---|---|---|---|---|---|
  | 4 Mbit/s | old | 1.05 s | 53 | 11 | 17 | 379 ms late | 1.24 s |
  | 4 Mbit/s | old | 1.05 s | 52 | 14 | 13 | 377 ms | 1.22 s |
  | 4 Mbit/s | old, after the new runs | 1.08 s | 54 | 16 | 12 | 357 ms | 1.28 s |
  | AUTO 50, rung 5 | old | 1.02 s | 51 | 14 | 0 | 684 ms | 1.37 s |
  | AUTO 60, rung 5 | old | 1.04 s | 63 | 15 | 0 | 630 ms | 1.30 s |
  | 4 Mbit/s | new | 0.34 s | 17 | 5 | 4 | 52 ms | 0.51 s |
  | 4 Mbit/s | new | 0.36 s | 18 | 5 | 5 | 46 ms | 0.50 s |
  | 4 Mbit/s | new | 0.34 s | 17 | 6 | 4 | 131 ms | 0.51 s |
  | AUTO 50, rung 5 | new | 0.40 s | 20 | 7 | 0 | 242 ms | 0.60 s |
  | AUTO 60, rung 5 | new | 0.32 s | 19 | 6 | 0 | 194 ms | 0.53 s |

  - **During the wait** the camera's sampled TX reports all ended without an ACK: 8.00 airings a report in the autos (the retry limit, 7 resends), 2.9 to 6.3 in the 4 Mbit/s mode, where the 68 ms lifetime ends a frame first. B got 13 to 39 video packets per 100 ms where it had 55 to 68. The camera's queue stayed at 19 ms or less and `host_drops` at 0: what is lost is lost in the chip.
  - **In the autos no frame arrived broken**, with a third of the frames arriving: the packet numbers have no gap, so the missing frames were never packetised (venc held by the full socket, D37; inferred from the numbering, venc's own counters were not read).
  - **Blind video was whole at once** in every run: the frame rate is back within the 100 ms after the link goes down, first a burst of the queued frames (7 to 9 frames in 100 ms), then the frame interval.
  - **Before T0** every run had the full frame rate and no broken frame.
  - **A synced jump with the new build** (one ground, 140 → 132 → 140, 14 s apart): both committed, the camera's link up throughout.
- **Review (one independent agent, before the runs):** reading the two failure counters and the report count apart could turn a failed report into an ACKed one (the counts are separate atomics), which would have put the early down off by up to 250 ms; fixed with a count of ACKed reports, so each report is counted in exactly one. Tests added for a receipt clearing the count, and for an ACK and failures in one call. Nothing found in the locking; no report comes while the link is down (receipts and blind video are group-addressed), so the count cannot hold the link down.
- **Raw logs:** `bench/logs/2026-12-17-early-blind/out/` (`v-*.csv` B's video packets, `cam-*.ndjson` the camera's `/live`, `a-*`/`b-*` the grounds; `eb-` is the new build, `ctl-` the old build's control after it, the rest the old build); the driver and reducers in `tools/` beside them (`t2.sh`, `rtpwatch.py`, `t2sum.py`, `t2an.py`); `summary.txt` is `t2sum.py` over all ten.
- **Counterpart:**
  - An abrupt cut, near field, one camera chip. A fade takes the return path away over seconds, and between "some ACKs lost" and "none" the early rule has not been run at all.
  - **The false-down side is not measured.** A jammed uplink (the camera losing 16 to 37 % of receipts and about 40 % of ACKs while all video arrived, seen earlier the same day with the second camera sending blind beside this one) is the case that must not trip it; the second camera was off for these runs. Only unit tests cover it.
  - One run per auto per build; the 4 Mbit/s mode has three each.
  - Frame lateness before T0 read higher in the new runs (p99 4.8 to 10.5 ms, max 10.6 to 14.4) than in the first old ones (p99 3.8 to 4.7, max 4.4 to 6.3). The host ran another session's jobs during the new runs (load average 7 to 16, where the first runs' was not recorded), and the old build's control under that load also rose (p99 5.7, max 8.9). The logger and both grounds are on that host. One control does not separate the build from the load.
  - 250 ms and 4 reports are a first guess; neither was swept.
  - B is the adapter that kept this camera on rung 1 when it was the acknowledging ground earlier the same day (not understood); here it only listens.
- **Verdict:**
  - **§5.5's "declaring down slowly costs little" is overturned:** the second costs about three quarters of the video, and what arrives is late (0.36 to 0.68 s) or broken. Changed in the same commit.
  - **The early link-down works on an abrupt cut:** the hole is 0.50 to 0.60 s where it was 1.22 to 1.37 s, in all five runs.
  - **Not yet shown safe:** no run on a jammed or fading return path. That run comes before this ships.

### 2026-12-18 the early link-down with a second camera jamming the return path (CV610 .142 RTL8733BU → RTL8812BU; Star6E .119 blind beside it)

- **Why:** the run the 2026-12-17 entry left open: does the early link-down (D49) take a link down that is lossy but alive?
- **Builds:** the camera ran the same two as on 2026-12-17: `dc960165` (trial tree `b5ec8c9`, "old") and `fe5778f2` (the same tree with the early link-down, "new"). Not this branch's own build. Ground: the x86 build of `b5ec8c9`, RTL8812BU `0bda:b812@1-1`, `--aifs 148`.
- **Setup:** camera .142 on channel 140, 60 % power, near field (the ground heard it at −38 dBm). Camera .119 (RTL8812EU), no ground linked, sending blind video on channel 124 beside it, 4 Mbit/s mode, about 780 datagrams a second. The camera's `/live` read from the LAN every 41 ms; the ground's video output logged per datagram. `b` in `/live` counts blind datagrams, so a link-down shorter than a sample still shows. Each arm is judged from 6 s after the ground's start to 4 s before its end.
- **What the jam is here:** with .119 running the camera lost 4.2 to 4.8 % of the ground's receipts in the 4 Mbit/s mode (1.03 airings a frame); with .119's link service stopped, 1.0 % (1.00 airings), one 50 s arm. The ground's power made no difference from the chip default down to 40 dB less (3.5 to 4.6 %, five 20 s arms). .119 at chip-default power: 2.2 % (one 30 s arm); .119 in its 12 Mbit/s mode: 6.3 % (one).
- **Results, .119 jamming:**

  | Arm | Build | Judged | Receipts lost | Link-downs | Blind datagrams | Video lost | Frames at the ground: whole / broken | Lateness p99 / max | Longest wait for a whole frame |
  |---|---|---|---|---|---|---|---|---|---|
  | 4 Mbit/s | old | 110 s | 4.8 % | 0 | 0 | 0.01 % | 5503 / 0 | 5.8 / 9.8 ms | 29 ms |
  | 4 Mbit/s | old | 110 s | 4.3 % | 0 | 0 | 0.00 % | 5502 / 1 | 5.8 / 11.3 ms | 29 ms |
  | 4 Mbit/s | old, after the new arms | 110 s | 4.2 % | 0 | 0 | 0.00 % | 5503 / 0 | 5.9 / 12.7 ms | 28 ms |
  | AUTO 50 | old | 110 s | 3.7 % | 0 | 0 | 0.01 % | 5502 / 1 | 7.1 / 12.7 ms | 30 ms |
  | AUTO 60 | old | 110 s | 2.2 % | 0 | 0 | 0.01 % | 6601 / 1 | 4.5 / 7.8 ms | 23 ms |
  | 4 Mbit/s | new | 110 s | 4.8 % | 0 | 0 | 0.00 % | 5502 / 1 | 6.2 / 12.4 ms | 30 ms |
  | 4 Mbit/s | new | 110 s | 4.3 % | 0 | 0 | 0.00 % | 5502 / 1 | 5.9 / 11.9 ms | 29 ms |
  | AUTO 50 | new | 110 s | 4.1 % | 0 | 0 | 0.00 % | 5502 / 1 | 6.3 / 11.8 ms | 30 ms |
  | AUTO 60 | new | 110 s | 2.5 % | 0 | 0 | 0.01 % | 6600 / 1 | 4.8 / 10.6 ms | 27 ms |

  The autos spent most of each arm on rung 4 (AUTO 50: old 58 % on 4 and 31 % on 5, new 74 % and 19 %; AUTO 60: 93 % and 84 % on 4), two steps down in each AUTO 50 arm and none in AUTO 60, either build.
- **Receipts switched off at the ground** (`--mute-usr1`, every 5 s, ten or eleven times an arm; its ACK responder stays on), .119 jamming, 4 Mbit/s, 60 s judged:

  | Off for | Build | Link-downs | Time down | Blind datagrams | Frames whole / broken |
  |---|---|---|---|---|---|
  | 0.5 s | old | 0 | 0 | 0 | 3001 / 1 |
  | 0.5 s | new | 0 | 0 | 0 | 3002 / 0 |
  | 0.8 s | old | 0 | 0 | 0 | 3002 / 0 |
  | 0.8 s | new | 0 | 0 | 0 | 3001 / 1 |
  | 1.3 s (**control: past the 1 s rule**) | old | 9 | 2.85 s | 2433 | 2999 / 3 |
  | 1.3 s (control) | new | 9 | 3.14 s | 2520 | 3002 / 0 |

- **Raw logs:** `bench/logs/2026-12-18-jam-uplink/` (`jam.sh`, `jaman.py`, `batch.sh`, `summary.txt`, `out/`). `out/void/` holds three burst arms in which the signal never reached the ground (the script looked for the wrong process name); they are not counted.
- **Counterpart:**
  - **The jam was light.** 2 to 6 % of receipts lost and 1.03 airings a frame, where the 2026-12-17 entry names 16 to 37 % and about 40 % of ACKs as the case that must not trip the rule. Those figures came with the Steam Deck as the ground; it was off the network, and this host's ground could not be made to lose more (power, .119's power and .119's mode all tried, above).
  - At this level the rule cannot trip by arithmetic: it needs ten receipts lost in a row and no reported frame ACKed in the same 250 ms. So these arms show that nothing else takes the link down, not that the margin holds under a heavy jam.
  - The bursts take the receipts away and leave the ACKs. Nothing here takes both away for 250 ms to 1 s and gives them back, which is where the two builds differ by design; the cut of 2026-12-17 is the only run of that.
  - No fade, one camera chip, near field, one arm per auto per build.
  - The 1.3 s control shows the logging sees a link-down; it is not a test of the early rule (both builds go down by the 1 s rule there).
- **Verdict:**
  - **No false link-down** in 4 arms of the new build under a light jam (440 s judged), nor with the receipts off for 0.5 and 0.8 s while ACKs arrive. The stream at the ground is the same in both builds.
  - **A reported frame the chip saw ACKed does hold the link up, on air:** 0.8 s without a receipt, no early down.
  - **Still open:** a heavy jam (the Deck as ground beside a blind camera), and a fade.

### 2026-12-19 the early link-down on a walk (CV610 .142 RTL8733BU → Steam Deck, TP-Link T3U Plus)

- **Why:** the two runs the 2026-12-18 entry left open: a heavy loss of receipts, and a fade.
- **Builds:** the camera ran the same two as on 2026-12-17: `dc960165` ("old") and `fe5778f2` (the same tree with the early link-down, "new"). Not this branch's own build. Ground: the Steam Deck with now-studio's trial AppImage (`now_link` of `b5ec8c9`, as checked on 2026-12-18), adapter `2357:012d` at USB 2, `--txpwr-qdb -4 --aifs 148` (read from its process during the session). The early link-down is in the camera only.
- **Setup:** camera .142 on the bench, channel 140, 60 % power, AUTO 50 for the walks. Camera .119 (RTL8812EU) beside it sending blind video on channel 124. The operator carried the Deck out and back by hand. Only the camera was logged, from the LAN: `/live` about 10 times a second, `/health` every second. A link-down's length is therefore known to 0.1 s; `b` in `/live` counts blind datagrams, so one shorter than a sample still shows. "Video lost" is the camera's count from the ground's receipts.
- **Pass 1, new build, out and back without reaching the edge** (10:07 to 10:11, 248 s linked):

  | Part | Receipts lost | Link-downs | Video lost | Airings a frame | Rung |
  |---|---|---|---|---|---|
  | 4 Mbit/s mode, 40 s | 6 to 34 % | 0 | 0 to 0.8 % | 1.15 to 1.84 | — |
  | AUTO 50, away, 70 s | 39 % (10 s steps: 25 to 74 %) | 0 | 0.3 % (0 to 1.5 %) | 1.69 | 1 to 4 |
  | AUTO 50, back, 140 s | 15 %, then 1 to 5 % | 0 | 0 | 1.12, then 1.01 to 1.08 | 1 up to 5 |

- **Passes 2 and 3, to the far end, where the link drops** (old 10:48 to 10:49, new 11:03 to 11:07):

  | | Old | New |
  |---|---|---|
  | Time at the far end | 30 s | 70 s |
  | Receipts lost there | 63 % | 62 % |
  | Link-downs | 3 | 8 |
  | A minute | 6.0 | 6.9 |
  | Their lengths | 0.8, 0.8, 1.5 s | 0.1, 0.1, 0.2, 0.2, 0.5, 1.1, 1.2, 2.6 s |
  | Time down | 3.1 s (10 %) | 6.1 s (9 %) |
  | Blind datagrams | 2806 | 5481 |
  | Video lost there | 1.8 % | 1.7 % |
  | Worst 10 s of video | 4.0 % | 4.6 % |
  | Airings a frame | 1.98 | 1.99 |

- **The rule's steps:** every step down on all three passes was one rung (8, 5 and 6 of them); none was the severe drop to the lowest rung. From the first step up at the far end to rung 5 took 9 s on both builds.
- **The operator's eye** (pass 2, old): "overall smooth step down and step up, reception on the edge only limited by FEC recovery". No word yet on pass 3 against it.
- **Raw logs:** `bench/logs/2026-12-19-walk-early-down/` (`walk.sh`, `walkan.py`, `rungsteps.py`; labels `new`, `old`, `new2`). The first 3 minutes of `new2` are the bench, and from 10:52:46 to 11:03:40 the Deck was linked to the other camera.
- **Counterpart:**
  - **One pass a build to the far end, by hand.** The new pass stayed there more than twice as long, and the operator lowered .119's power (to −40 qdB from −12) while the Deck was on that camera between the two, so the jam beside the camera was not the same. The 2026-12-13 walks spread more from walk to walk than any difference seen here.
  - **Pass 1 is not a fade to the edge and has no old-build twin.** It shows the new build holding at a loss of receipts the bench could not make; it does not show the old build doing worse or better there.
  - **Five of the new build's eight link-downs lasted 0.1 to 0.5 s.** The old rule needs a second without a receipt, so it would not have taken those. Each is a short spell of blind video on a link that came back at once. Whether that looks better or worse than staying linked is not in these numbers: video lost is the same, and nothing was logged at the Deck (no broken frames, no lateness).
  - The camera's `rx.rssi` is a slow average (it read −51 dBm through a one-minute walk to the far end); nothing here rests on it.
  - One camera chip, one ground adapter, and the trial tree's build.
  - **All three passes ran under .119's jam, and most of the receipts lost were its doing, not the distance's** (the entry below, measured the same day). Pass 1 is therefore a jam test with a fading signal. The far-end comparison is of two builds under the same jam, not of a clean fade.
- **Verdict:**
  - **No false link-down under a heavy loss of receipts:** 100 s at 38 % (10 s steps of 25 to 74 %; the last 30 s of the 4 Mbit/s part and the 70 s away) on the new build, the link up throughout.
  - **At the far end of a fade both builds go down, about as often** (6.0 and 6.9 a minute at 62 to 63 % of receipts lost) **and lose the same video** (1.8 and 1.7 %). The new build's downs are shorter and it takes short ones the old rule does not.
  - **No gain shown in a fade.** The early link-down's measured gain is still the abrupt cut of 2026-12-17 only.
  - **Still open:** repeat passes with the same route and jam, the picture judged side by side or logged at the ground, other camera chips, this branch's own build.

### 2026-12-19 a blind camera beside the linked one: what it does to the return path on a walk (CV610 .142 RTL8733BU → Steam Deck, TP-Link T3U Plus)

- **Why:** the walks above lost 25 to 74 % of the ground's receipts while the video arrived. Is that the distance or camera .119 sending blind beside .142?
- **Builds:** camera `b2bca640`: the trial tree `b5ec8c9` (the old link-down rule) with a log of the chip's SNR and EVM for the peer's frames, every 100 ms. Ground: the same tree and log in the Deck's AppImage (`ea0498ca`), TX power 100 %. Trial builds, in no PR.
- **Setup:** as above, AUTO 50, the same route. Run A (11:31, and standing at one spot 11:37 to 11:42 while the Deck's power was stepped): .119 sending blind on channel 124 beside .142. Run B (11:46): .119 powered off.
- **How an ACK lost is counted:** the ground counts every copy of a video frame it hears and every new frame. A copy of a frame it already has means the camera sent it again, so the ACK did not arrive. ACKs lost per airing = 1 − 1 / (copies heard a frame).
- **Results, grouped by the level the camera heard the Deck at, whole seconds with the link up:**

  | Camera hears the Deck at | ACKs lost, .119 blind (seconds) | ACKs lost, .119 off (seconds) | Receipts heard of 40 a second, blind / off |
  |---|---|---|---|
  | −45 to −50 dBm (bench) | 2 % | 0.0 % | 38 / 39.5 |
  | −81 to −84 | 41 % (46) | 5 % (4) | 30 / 38 |
  | −84 to −87 | 45 % (50) | 6 % (6) | 27 / 37 |
  | −87 to −90 | 44 % (79) | 13 % (28) | 25 / 33 |
  | −90 to −93 | 54 % (32) | 16 % (49) | 15 / 23 |

- **The video path** was the same in both runs: under 4 % of frames missed their first airing down to the level where the video itself fails (SNR under about 16 in the chip's raw units on rung 1; 30 to 70 % lost below it, both runs).
- **The fade without the jam** (run B): the signal fell 30 dB in about 10 s, the rule went from rung 5 to rung 1 within those 10 s, 0.3 to 0.7 % of video lost per 5 s. Back at a bench-level signal, rung 5 came about 10 s later.
- **Raw logs:** `bench/logs/2026-12-19-walk-sig/` (`ground-sig-*.ndjson`, `camera-live.ndjson`, `sigdir.py`, `sigan.py`).
- **Counterpart:**
  - One run each way, by hand; run B has 4 to 6 s in two of the rows. The blind rows are from the standing test, where the Deck's power was stepped, run B's from a walk at full power.
  - The flat 41 to 45 % across 9 dB is read as a jam with a fixed duty (.119 sends about 40 % of the time); that is an inference from the curve. What is measured is the difference with .119 off.
  - SNR and EVM are the chips' raw figures, not calibrated, and only of frames that were heard.
  - A power change in now-studio stops the Deck's ground for about 5 s (eight holes in its log, a link-down at each).
- **Verdict:**
  - **An unlinked camera beside the linked one takes about 40 % of the ground's ACKs away once the ground's signal is weak** (5 to 16 % without it at the same levels). At the bench it is 2 % against none.
  - **A walk with a blind camera beside the linked one is a jam test, not a range or fade test.** That holds for every walk of 2026-12-19 before 11:46, and for the Deck figures of 2026-12-17 (16 to 37 % of receipts).
  - **Without the jam both directions fade together**, and the rate rule followed a 30 dB fade with under 1 % of video lost.

### 2026-12-20 devourer back on plain upstream (`fd9bdaf`): smoke (RTL8812BU ↔ RTL8812BU)

- **Why:** OpenIPC/devourer #621 merged, so the vendored tree goes from `d76fb90` plus that PR's change to plain upstream (`third_party/README.md`).
- **Setup:** `now_bench`, `0bda:b812@2-1` (role 0) and `0bda:b812@8-1` (role 1), channel 36, MCS4, 1400 B, 500 frames/s each way, −40 qdB, 15 s, near field (RSSI −33 to −35 dBm). Both ends of a run on the same tree; order old, new, new, old.
- **Results,** whole runs, from the summary lines:

  | | Old 1 | New 1 | New 2 | Old 2 |
  |---|---|---|---|---|
  | `@2-1` → `@8-1`: lost of 7501 | 1 | 0 | 0 | 0 |
  | retried | 166 | 128 | 70 | 67 |
  | `@8-1` → `@2-1`: lost of 7505 to 7509 | 1 | 1 | 1 | 0 |
  | retried | 135 | 49 | 32 | 35 |
  | latency p99, ms (`@2-1`, `@8-1`) | 3.8, 3.5 | 3.7, 3.7 | 3.4, 3.7 | 3.3, 3.3 |

- **Builds:** host `ctest -L now` 25/25; `now_link`, `wbn_rc` and `wbn_venc` cross-build for the CV610, SSC338Q and SSC378QE.
- **Raw logs:** `bench/logs/2026-12-20-smoke-devourer-fd9bdaf/`.
- **Counterpart:**
  - **One chip family.** No RTL8733BU, RTL8812EU, RTL8812CU, RTL8812AU or MT7612U ran on this tree, so no camera chip did, nor the MT7612U, whose USB and receive code changed the most.
  - New 1 logged two failed register reads (`LIBUSB_ERROR_PIPE`) and one skipped DIG tick on `@8-1`; the old runs here logged none. The same adapter logged 18 of them on an earlier tree (above).
  - The access settings and the ACK rates (D47, D48) were not set in these runs.
- **Verdict:** no difference between the trees on this pair: 2 frames lost of 30013 on the old, 2 of 30018 on the new. Still open: a camera.

### 2026-12-23 a view-only ground (`--mute`): silent, and what it reports (RTL8812BU → RTL8812BU; CV610 .142 RTL8733BU → two RTL8812BU)

- **Why:** `--mute` becomes a supported view-only ground. By reading, a muted ground's link rose when another ground was linked, and it could then send.
- **Setup:** `now_link` both ends, `0bda:b812@2-1` (camera) and `0bda:b812@8-1` (ground), channel 36, 8 Mbit/s mode, −40 qdB, 1400 B at 500/s (trial 3: 300/s), near field (RSSI −31 to −34 dBm), arms of 10 to 40 s, one run each. Two adapters only in trials 1 to 6, so no real second ground there: in trials 2 to 5 the camera was a scratch build that always says it hears a ground, from trial 3 also held its link up, and in 4 and 5 tagged its control for another ground (`fake-camera.patch` beside the logs).
- **Results:**

  | Trial | Before | After |
  |---|---|---|
  | 2: muted, control fed in, `/mode` and `/jump` posted: frames the camera heard | 1021, and it obeyed both | 0 in 32 s, both 409 |
  | 5: muted, camera at `--retry 1` (not its default 7), sends 50 control/s for another ground: "lost" a second | 50 to 53, `degraded` | 0 or 1, `good` |
  | 4: as 5 with the camera's default 7 retries and no ACK: "lost" a second | 58 to 65 | 15 to 27, `degraded` |

  - Trial 3, does a muted chip ACK: 6.86 airings a report muted, 1.01 with a normal ground, 6.83 muted again after that one was killed (SIGKILL). None is left armed.
  - Trial 6, the final build with an unmodified camera: the camera's heard count stood still for the 29 s after the normal ground's last frames, a scan by the muted ground included; `per_s.received` 499 on both.
  - **Trial 7, a real second ground** (the CV610 on its installed release, live venc video, channel 140, −12 qdB; `@2-1` linked, `@8-1` view only, no key on either): over 20 s both delivered 1000 access units (50.1/s, 14.7 Mbit/s, rung 5), 0 damaged, by `now_h265`. The view-only ground lost 41 frames in 31 s, 0 to 8 a second of about 815 (27 packets rebuilt, 1 FEC block failed, outside the 20 s), said `good` in all 31 s and `other_ground`; the linked one lost 0.
  - **Trial 8, the same with this build on the CV610 and one key on all three** (channel 36; 100 control/s fed to the view-only ground, `/mode` and `/jump` posted). Now: 0 control at the camera, both 409, and the camera heard 37 to 41 frames a second, the linked ground's 40 receipts alone. Before: 791 control delivered, the mode set, the camera moved to channel 40, and **the linked ground lost its link for the rest of the run** (10 s of the camera's log, 25 s of its own).
  - **Trial 9, trial 7 with every end at its lowest power** (−127 qdB asked; the RTL8812BU applies −126): over the whole runs the view-only ground at −49 dBm lost 0.25 % (64 of 25 492, 49 packets rebuilt) against 0.16 % (41 of 25 286, 27 rebuilt) at −35 dBm; the linked one 0 in both, at −52 and −37 dBm. Both delivered 1000 access units, 0 damaged. So nothing here points to an overloaded receiver at −35 dBm.
  - Trial 1, `--range-km 10`: the `up` line says AIFS 113. `per_s` recomputed from the pushed totals: 719 snapshots, 0 differences, on the build of that hour; `lost`, `fec_pct` and the stall rule changed after it (rechecked under "before the merge", below).
- **Raw logs:** `bench/logs/2026-12-23-view-only/`.
- **Counterpart:**
  - **One ground chip, one camera board,** near field, one run an arm; trials 1 to 8 were not at the lowest power (grounds −40, the camera −12). devourer notes that an RTL8733BU and an MT7612U answer frames to their own factory address with nothing armed; not tested here.
  - Trial 4's remaining loss is taken to be real: 91 % of the reported frames expired in the camera's chip there and none in trial 5.
  - The muted ground still said `degraded` in 2 of 15 seconds outside the scan in trial 6 (`rx_lost`, over 1 %): blind video is sent once, so near the 1 % line the verdict moves.
  - Silence was counted by the camera's receiver. Nothing listened for energy that is not a frame.
- **Verdict:** a muted RTL8812BU ground sends no frame the camera can hear, and before this change it did. Beside a real linked ground on a CV610 it changed nothing for the pilot. Still open: the other ground chips, and range.

### 2026-12-23 before the merge: the capabilities to view-only stack against main, two grounds at once, and a flight's changes (CV610 .142 RTL8733BU → two RTL8812BU)

- **Setup:** live venc video, near field, every end at its lowest power (−127 qdB asked, −126 on the RTL8812BU; RSSI −48 to −52 dBm). Trials 10 to 13: the camera on its installed release, channel 140, no key at the grounds. Trial 14: this build on the camera, channel 36.
- **Trial 10, an ordinary ground, main (`ba40045`) against the stack,** order main, new, new, main, 16 s an arm: 0 of about 10 660 frames lost in each; the camera heard 642 to 664 receipts and lost 0 and 5 on main, 1 and 2 on the stack; video resent 46 and 86 of about 13 400 on main, 85 and 80 on the stack; CPU 0.82 to 0.86 s on both.
- **Trials 12 and 13, two grounds that both transmit,** 76 s: with `other_ground` held for 1 s one ground fell back to `none` 17 times, up to 0.9 s, and the other never: the camera's receipts can name one ground only for 1.9 s. Held for 5 s: not once on either.
- **Trial 14, 71 s of a view-only ground with another key,** fed 100 control/s, a jump and a mode posted (both 409): `other_ground` with the pilot up, `other_key` 4 to 5 s after it left, `other_ground` again when it returned; the camera restarted and no false loss was shown; the pilot's jump to channel 40 committed, and the view-only ground, left on 36, said `down`. The camera delivered no control from it and heard no frame in the 13 whole seconds without a pilot.
- **`per_s` on the final code,** recomputed from the pushed totals of trials 13 and 14: 4375 snapshots, 0 differences, FEC at work in most; the largest `/live` 759 bytes.
- **Raw logs:** `bench/logs/2026-12-23-premerge/`.
- **Counterpart:**
  - In trial 14 the view-only ground lost 0.86 % (372 of 43 417; 217 packets rebuilt, **22 FEC blocks failed**) and its verdict moved between `good` and `degraded` around the 1 % line. The loss is real: the camera resent about 2 % of its frames to the pilot there. A view-only ground has no ACK to ask for one again.
  - One run an arm, near field, RTL8812BU grounds only. No range, no walk, and no other ground chip.
  - An earlier run of trial 12 was void (a test harness posted scans to it) and is not used.

### 2026-12-23 camera settings from the ground (D51, draft): the first run on a camera (CV610 .142 RTL8733BU → RTL8812BU)

- **Setup:** commit 89815c0 on both ends, the camera's run from `/tmp` with its own conf and services put back after; live venc video, channel 140, near field, the ground at −127 qdB. The camera at −127, and at −12 (its own setting) for the steps that needed a change to be seen. One run of each step.
- **A power kept:** −127 to −12, the ground's RSSI −47 to about −35 dBm; `ok` 0.6 s after the keep, saved.
- **Not kept:** back at 20 s with the link up.
- **The ground stopped during a lower trial (−12 to −127):** back on −12 by the camera's second look, about a second after the ground's SIGTERM.
- **`wbn_set` killed during a trial:** `now_link` took the power back by itself. **`now_link` killed during a trial:** up again on the saved power.
- **A jump to 136 during a trial:** the power held across the retune (−36 dBm before, −32 on 136) and the trial went on. A `/set` during the jump: 409. A mode change during a lower trial: the trial went on.
- **FEC** auto, off, on: `ok` in 0.5 to 0.7 s, venc's own value agreeing at the end. Record from power-on: 0.5 s. Record with no card: refused, `no_card`.
- **Raw logs:** `bench/logs/2026-12-23-camera-settings/` (`asks.txt`: every request and answer).
- **Counterpart:**
  - The first ground run lost 0 of 68 731 video frames in 84 s. The second lost 12 of about 77 000 in 101 s, all in one second among the jump and mode steps (1 packet rebuilt, 1 FEC block failed).
  - For up to 1 s after `trying` the camera still reported the old power and no `trial`. Fixed, and confirmed at d2ac4e5, below.
  - Not seen on a camera: a refused way back to 0 (no chip refused a write here), or an answer after a failed read of the state.
  - Not tried: recording to a card (none fitted), range, flight, any other camera or ground chip.
- **Again at d2ac4e5, installed on the camera,** 60 s, 0 of 48 200 video frames lost: `trying` came with its own values 8 of 8 times, and the way back at 20 s held. Ten power writes through `wget` took 80 ms more than ten reads of `/live`: about 8 ms each, on a 10 ms clock, one run.
- **The chip's floor:** at −80, −100 and −127 qdB the ground's RSSI was the same, about −47 dBm, against −35 at −12, though the chip answers each as applied. Where between −12 and −80 it stops was not measured.
- **Verdict:** on this camera a power that is not kept, or that loses the link, goes back, whichever program dies.

### 2026-12-23 the camera's power, −12 to −127 qdB (CV610 .142 RTL8733BU → RTL8812BU)

- **Setup:** d2ac4e5 on the camera, channel 140, near field, one sweep down and one up. The ground's RSSI, down/up: −12: −37/−35 dBm; −32: −41/−39; −52: −47/−45; −64: −50/−43; −80 and −127: −48/−48.
- **So:** about 10 dB from −12 to −52, as asked; under about −52 no reliable fall.
- **Counterpart:** the same setting differed by 1 to 6 dB between the passes. 0 of 65 431 video frames lost in 81 s, near field only.
- **Raw logs:** `bench/logs/2026-12-23-txpwr-floor/`.

### 2026-12-23 auto TX power (D52): the first run on a camera (CV610 .142 RTL8733BU → RTL8812BU)

- **Setup:** 1ae3863 on both ends, then the camera with the fix below; from `/tmp`, the installed service and its settings put back after. Live venc video in AUTO 50, channel 140, near field, the ground at −127 qdB. One run of each step.
- **Fixed powers, 12 s each:** −52, −30, −12, −6, 0 qdB heard at −45.9, −39.7, −36.1, −34.5, −33.5 dBm; about 9 600 frames and none lost at each; rung 5 throughout. Full power did not overload this ground at this distance.
- **Auto from 0:** down 4 qdB a second after 10 s, to −32 in 25 s, one more step to −36, then still, at −41 dBm: 0 of 47 985 lost in 60 s, 1 of 20 163 on the way down.
- **A power write a second for 40 s (−34/−30):** 0 of 32 078 lost, against 0 of 31 912 without.
- **Heard too weakly** (held at −72, −46 dBm, then freed): up to −40 in 0.24 s from the first poll.
- **No receipts, video still arriving,** 3 times: at the limit after 0.57 to 0.62 s, nothing lost meanwhile. **The ground stopped,** 5 times: 0.57 to 0.67 s; linked again 1.5 s after its start, 4 of 4.
- **A fault this found:** in 2 of 8 relinks the first step down came after 1 s, not 10: a first weak reading cut the calm short. Fixed; then 10.0 s in 4 of 4, started in auto with a limit of −4, which held; 0 of 35 677 lost in 45 s.
- **Raw logs:** `bench/logs/2026-12-23-auto-txpwr/`.
- **Counterpart:**
  - Over the whole trial, recounted from the ground's per-second lines: 5 of 509 122 video frames lost, all heard at about −33.5 dBm, so at or near full power; four packets rebuilt and **one FEC block failed**, in the 3 s run in which the camera's program was swapped.
  - `p0-all-at-minus52.ndjson` is void as a sweep: no power write reached the camera.
  - The path was still and near. A fade, a body between the ends, range, interference, a second ground, retries sending it up, lost frames sending it up and an overloaded receiver were not seen on the air.
- **Verdict:** near field it does what it should. The §9 kill line (against a fixed power at the limit on the same path) is open until the walk.

### 2026-12-23 auto TX power, a walk (CV610 .142 RTL8733BU → Steam Deck, T3U Plus 2357:012d)

- **Setup:** 18bb57e on both ends, installed; auto with no limit, marks −45/−40; the Deck at 0 qdB; channel 140, AUTO 50. Two laps to link loss and back, 214 s. The two laps at fixed full power were not walked.
- **Auto went to full at 75 and 139 s,** 8 s before the first losses of note. The path did it: the camera, hearing the Deck at a fixed power, went from −32 to −64 dBm in 3 to 4 s, and from −34 to −64. Auto has about 12 dB on this camera.
- **Beside the camera** it jumped up at mean readings of −33 to −41 dBm, by up to 40 qdB. A short dip counted twice is the likely cause (the next entry); not proven, the service keeps no log of the readings.
- **What ran out first, both ends at full power:** the video, both laps. Its loss passed 1 % at −72 to −75 dBm at the Deck with the replies still on time (at most 28 ms apart at the camera); they faltered 1 to 4 s later, the camera hearing the Deck at −82 to −86.
- **Replayed** with one path and 12.4 dB per 52 qdB: at full 49 % of the time with −45, 40 % with −55, 35 % with −60 (56 % in fact).
- **Raw logs:** `bench/logs/2026-12-23-auto-walk/`; the two ends' clocks are matched to within a few seconds, by the link coming up.
- **Counterpart:** 23 652 of about 169 900 video frames lost, **270 FEC blocks failed**, 13 s with the link down: nearly all under −70 dBm with the camera at full power.
- **Verdict:** none against the §9 kill line: there is no fixed-power lap to compare. The marks are now −60/−55 (operator), not yet tried on the air.

### 2026-12-23 auto TX power, auto against full power, a lap each (CV610 .142 RTL8733BU → Steam Deck, T3U Plus 2357:012d)

- **Setup:** ac2a8b2 on the camera (marks −60/−55), 18bb57e on the Deck at 0 qdB; channel 140, AUTO 50; one run, out to link loss and back: auto in seconds 20 to 104, then full power (kept, auto off) in 155 to 228.
- **Auto below full power,** 33 whole seconds, mean −38 qdB, the weakest second at −54 dBm: 0 of 26 405 video frames lost.
- **By the Deck's RSSI, auto / full:**
  - −55 dBm and stronger: 0 of 38 413 / 2 of 23 444 lost.
  - −65 to −55: 10 of 2 387 (**1 FEC block failed**) / 5 of 4 059 (none).
  - −72 to −65: 5 of 3 254 / 8 of 2 445 (1 failed).
  - under −72: 53 % of 23 414 / 45 % of 28 922, 83 / 130 blocks failed; link down 9 / 11 s. Auto was at 0 qdB throughout this part.
- **On the way out** auto was back at full power at 17:24:40, about 6 s before the losses of the far end. The 10 frames above fell within half a second of that; at full power the same stretch lost 5.
- **Raw logs:** `bench/logs/2026-12-23-auto-walk2/`; clocks matched to about a second.
- **Counterpart:**
  - One lap each, so no spread to judge against. The whole laps: auto lost 12 405 of 67 468 (84 blocks failed), full 13 114 of 58 870 (131), nearly all under −72 dBm at full power.
  - Two jumps beyond need, nothing lost: −52 to −12 within 0.25 s at 17:24:36, the Deck's seconds at −46 before and −31 in it, and −52 to 0 at 17:25:48, as the lap ended. Both by the weak-reading branch (a step down 1 s later). Likely one short dip counted twice: readings from before a step up came after it and were made up for again. Shown in simulation, where a dip to −64 dBm gives these 40 qdB; not on the air, as the service logs no readings. Fixed after this run.
  - Not covered: flight, interference, another camera or ground chip.
- **Verdict:** auto did no worse than full power where it was turned down. The §9 kill line asks for two fixed runs to compare; there is one.

### 2026-12-23 the RTL8812BU stores wrong register writes: links that go one-way (five adapters; devourer #630)

- **Why:** an 8812BU ground kept its video and stopped sending until it was started again.
- **What it is:** with traffic running, a register write on this chip now and then stores the data of the control transfer before it, with no error. devourer's 100 ms counter reset wrote whole registers, so `0x9a4` could take a value that silences TX and keep it. Writing that value by hand stops TX too.
- **Method:** patterns written to an unused register and read back while a link ran, near field at the lowest power, 0 to 3 other threads reading registers.
- **Wrong writes, receiving / sending:**

  | Adapter | Receiving | Sending |
  |---|---|---|
  | RTL8812BU | 1466 of 801 940 | 14 of 762 101 |
  | RTL8812AU | 0 of 922 884 | 0 of 1 061 651 |
  | RTL8812EU | 0 of 72 680 | 0 of 91 656 |
  | RTL8812CU | 0 of 65 348 | 0 of 50 052 |
  | MT7612U | 0 of 52 551 | not run |

- **The fix** (OpenIPC/devourer #630, open; not in `third_party/`): old and new in turn, 48 s with three threads reading registers: old, link down in 2 of 3 rounds; new, up in 3 of 3. Channel changes under about 1800 frames/s: 5 of about 1800 left a wrong setting before, none of about 2700 after.
- **Raw logs:** `bench/logs/2026-12-23-8812bu-wrong-writes/`.
- **Counterpart:**
  - The link-down rounds had register readers added; at the normal pace the fault is far rarer, and no round there lost the link.
  - Still exposed: fast hops, and anything written while a second program reads registers. A full channel change makes about 30 % more transfers; no slower on USB 3 within a band (5.7 to 5.8 ms against 6.2 to 6.3), 0.3 ms slower across bands. USB 2 was not measured.
  - What the chip does wrong inside is not known. The two smaller counts (8812EU, 8812CU) would not show a fault ten times rarer than the 8812BU's.
- **Verdict:** a driver fault with a fix upstream. Until the bump, an 8812BU end can go one-way and needs a restart.

### 2026-12-23 the Steam Deck's built-in RTL8822CE as the ground, without an IOMMU (RTL8812BU → RTL8822CE, PCIe)

- **Why:** a ground without a dongle. The Deck (LCD) offers no IOMMU, so devourer ran in a trial mode that uses the card without one, and `now_bench` / `now_link` with a trial `--adapter pci:` (logs, `now-pci.patch`).
- **Setup:** channel 36, `0bda:b812@2-1` on the PC as the camera, −127 qdB both ends unless said, close by; the Deck farther off than the second 8812BU.
- **Hardware ACKs,** airings per frame, 200 frames/s each way, 8 to 13 s: to the Deck 1.05 (5.0 with its responder off), from the Deck 1.07 (6.1 off).
- **Fixed MCS3, 400 frames/s down, 40 receipts/s up,** 10 to 11 s, one run each:

  | Ground | Its power | Receipts heard a second | Video lost of | RSSI of the ground at the camera |
  |---|---|---|---|---|
  | RTL8822CE | −127 qdB | **33.8** | 9 of 4400 | −58 |
  | RTL8822CE | −60 qdB | 37.6 | 1 of 4400 | −53 |
  | RTL8812BU | −127 qdB | 38.5 | 1 of 4000 | −49 |
  | RTL8812BU | −127 qdB, again | 39.5 | 1 of 4000 | −49 |

- **`now_link`,** video offered above the rate: up 37 of 37 s with the RTL8822CE, 36 of 36 with an RTL8812BU.
- **Raw logs:** `bench/logs/2026-12-23-deck-8822ce-direct/link/`.
- **Counterpart:**
  - At the lowest power 15 % of the Deck's receipts did not arrive, against 1 and 4 % of the 8812BU's; the Deck stood farther off (5 to 9 dB weaker), so this does not compare the two radios.
  - No range, no walk, no camera chip, no run over a minute. The Deck has no Wi-Fi of its own meanwhile.
  - Without an IOMMU nothing confines the card's memory accesses: a driver fault can overwrite any memory.
  - It needs two devourer changes that are not upstream yet; without one of them data rides the management queue, and D20's lifetime does not reach it.
- **Verdict:** works near by; not a supported adapter.

### 2026-12-24 devourer at plain upstream `20eb5c0`: smoke (RTL8812BU ↔ RTL8812BU)

- **Why:** OpenIPC/devourer #630 merged, the fix for the RTL8812BU's wrong register writes (2026-12-23 above). `third_party/README.md` has what else came along.
- **Setup:** `now_bench`, `0bda:b812@2-1` (role 0, 15 s) and `0bda:b812@8-1` (role 1, 18 s, started 2 s earlier), channel 36, MCS3, 1400 B, 500 frames/s each way, −127 qdB, near field (RSSI −43 to −48 dBm). Both ends of a run on the same tree; order new, new, old, new, old, the last three straight after one another. Old is `fd9bdaf`.
- **Results,** whole runs, from the summary lines:

  | | New 1 | New 2 | Old 1 | New 3 | Old 2 |
  |---|---|---|---|---|---|
  | `@2-1` → `@8-1`: lost of 7501 | 25 | 33 | 22 | 18 | 28 |
  | retried | 288 | 201 | 391 | 230 | 299 |
  | `@8-1` → `@2-1`: lost of 9002 to 9005 | 31 | 38 | 39 | 20 | 33 |
  | retried | 445 | 190 | 423 | 260 | 385 |
  | latency p99, ms (`@2-1`, `@8-1`) | 38, 19 | 9, 9 | 47, 39 | 18, 21 | 10, 9 |

- **Builds:** host `ctest -L now` 32/32; `now_link`, `wbn_rc` and `wbn_venc` cross-build for the CV610, SSC338Q and SSC378QE.
- **Raw logs:** `bench/logs/2026-12-24-smoke-devourer-20eb5c0/`.
- **Counterpart:**
  - The loss, 0.2 to 0.4 %, is on both trees and higher than on 2026-12-20 (0 to 1 lost a run, at −40 qdB and −33 to −35 dBm). The lower power and other traffic on the channel are likely causes; neither was separated.
  - Only the RTL8812BU, and no test of the fix itself here: that is in the 2026-12-23 entry. The RTL8733BU, RTL8812AU and RTL8812EU, a camera, and a channel change on USB 2 (25 to 39 % slower, says upstream's maintainer) were not run.
- **Verdict:** no worse than `fd9bdaf` on this pair.

### 2026-12-24 devourer at plain upstream `92cab87`: smoke (RTL8812BU ↔ RTL8812CU)

- **Why:** the devourer changes for a PCIe card (#633, #635, #638) are upstream. For USB adapters only comments changed, plus one RTL8812CU stop step that is skipped off PCIe; this checks that.
- **Setup:** `now_bench`, `0bda:b812@2-1` (role 0) and `0bda:c812@7-1` (role 1), 14 s each, channel 36, MCS3, 1300 B, 500 frames/s each way, −127 qdB, near field (RSSI about −45 to −48 dBm). Both ends of a run on the same tree. Builds of #115 with `NOW_PCIE` off.
- **Results,** frames lost, both ways together, in the order run. About 14 000 were sent a run; about 10 400 count, the rest went out before the link was up:

  | new 1 | old 1 | old 2 | new 2 | old 3 | new 4 | new 5 | old 6 | new 7 | old 8 | old 9 | new 10 |
  |---|---|---|---|---|---|---|---|---|---|---|---|
  | 9 | 27 | 17 | 417 | 883 | 203 | 27 | 13 | 10 | 49 | 11 | 78 |

- **Again, about a minute later,** same setup. An analog 5.8 GHz video transmitter had been running at bench distance; it was off for these:

  | new 1 | old 2 | old 3 | new 4 | new 5 | old 6 | old 7 | new 8 |
  |---|---|---|---|---|---|---|---|
  | 679 | 1202 | 288 | 18 | 140 | 15 | 281 | 36 |

- **After a restart of the PC,** 19:34 to 19:37, transmitter off, the RTL8812BU now at `@1-1` on USB 2 (before: USB 3). About 13 100 frames a run count here:

  | new 1 | old 2 | old 3 | new 4 | new 5 | old 6 | old 7 | new 8 |
  |---|---|---|---|---|---|---|---|
  | 9 | 51 | 7 | 39 | 3 | 1599 | 27 | 6 |

- **Builds:** host `ctest -L now` 32/32, with `NOW_PCIE` on and off; `now_link`, `wbn_rc` and `wbn_venc` cross-build for the CV610, SSC338Q and SSC378QE.
- **Raw logs:** `bench/logs/2026-12-24-devourer-92cab87/` (`reduce.py` beside them).
- **Counterpart:**
  - Three runs in a row lost 203 to 883 frames, on both trees, the most on the old one. The losses came back with the video transmitter off, so it is not the (only) cause. After the restart one run of eight was bad, the worst of all, on the old tree. The cause is open: something on the channel, the PC or an adapter.
  - Over all 28 runs, 14 a tree, the median loss is 0.27 % on the new tree and 0.32 % on the old one, the most 6.5 % and 12.2 %; over 1 % in 4 and 5 runs. With this spread a small difference cannot be ruled out.
  - One start on the new tree (`new5`, the RTL8812BU) needed a second try to load its firmware, and none on the old one. The same was seen at that port before (search `FW ready`).
  - Only this pair. No camera, no RTL8733BU, RTL8812AU, RTL8812EU or MT7612U.
- **Verdict:** no regression seen against `20eb5c0` on this pair; the spread would hide a small one.

### 2026-12-24 the Steam Deck's built-in RTL8822CE as the ground of a real camera (`now_link`, near field)

- **Why:** the only run so far with this card had an RTL8812BU as the camera; that end missed 307 of 1400 receipts (22 %) at −60 dBm, against 96 of 1441 (7 %) at −51 dBm with a USB RTL8812BU as the ground. Card or distance was open.
- **Setup:** the operator's camera, link id 5743, channel 140, its settings untouched, MCS1 towards the ground. The Deck as the ground at −127 qdB: its own card (`pci-direct`, under devourer's runner) and a TP-Link T3U Plus (RTL8812BU, `2357:012d`, USB 3) in turn, nothing moved. `now_link` of the build before `main` 26558bc with the same `src/radio.cpp` and devourer. Run by another session of the operator's.
- **Results,** the camera's counters from its `/health`, recounted from the logs:

  | Run | Ground | Up, s | Receipts missed | Video frames lost | Longest gap, ms |
  |---|---|---|---|---|---|
  | p1 | RTL8822CE | 29 of 29 | 4 of 1081 | 32 of 22011 | 47.9 |
  | u1 | RTL8812BU | 31 of 31 | 12 of 1199 | 6 of 25008 | 51.6 |
  | p2 | RTL8822CE | 29 of 29 | 8 of 1115 | 34 of 23308 | 47.0 |
  | u2 | RTL8812BU | 31 of 31 | 12 of 1159 | 2 of 24320 | 54.7 |
  | p3 | RTL8822CE | 29 of 29 | 8 of 1120 | 29 of 23141 | 49.7 |
  | u3 | RTL8812BU | 31 of 31 | 12 of 1193 | 7 of 24998 | 55.3 |
  | p10m | RTL8822CE | 599 of 599 | 149 of 23921 | 644 of 498488 | 57.0 |

- **Raw logs:** `bench/logs/2026-12-24-deck-8822ce-camera/` (`sum.py` beside them).
- **Counterpart:**
  - The RTL8822CE loses more of the video in every run, 0.13 to 0.15 % against 0.01 to 0.03 %.
  - Near field only. The 22 % did not come back with either adapter, so nothing points at the card; whether distance or a weak signal did it is still open. The camera read about −49 dBm in every run, for both: that was `rx.rssi`, the mean since its `now_link` started, which hardly moves (corrected 2026-12-24; the present value is `health.rssi_dbm`).
  - During the RTL8812BU's runs the Deck's own card was on its normal Wi-Fi. An analog video transmitter was on during the short runs and off during the long one.
- **Verdict:** works near by for 10 minutes. No range, no weak signal, one Deck.

### 2026-12-24 heavy loss in single runs: channel 36 against 165 (RTL8812BU ↔ RTL8812BU)

- **Why:** 9 of the 28 runs with devourer `92cab87` and `20eb5c0` above lost more than 1 %, on both trees, also after a restart of the PC.
- **Setup:** `now_bench` as there (MCS3, 1300 B, 500 frames/s each way, −127 qdB, 14 s), but two RTL8812BUs, `@2-1` and `@8-1`, both on USB 3. 24 runs, the channels in turn. No analog transmitter; the camera sending on channel 140. Run by another session of the operator's.
- **Results,** lost of the frames that count, both ways:

  | Channel | Runs | Over 1 % | Median | Worst |
  |---|---|---|---|---|
  | 36 | 12 | 1 | 0.35 % | 1.62 % |
  | 165 | 12 | 0 | 0.11 % | 0.40 % |

- **Raw logs:** `bench/logs/2026-12-24-8812bu-pair-ch36-ch165/` (`red.py` beside them).
- **Counterpart:**
  - Channel 36 carried other Wi-Fi and 165 none, but the seconds with loss did not have more foreign frames than the others, so the cause on 36 is not shown.
  - No run came near the 12 % of the earlier pair. The RTL8812CU, the USB speed and the hour changed together, so this does not clear or blame the RTL8812CU: that takes the old pair on both channels.
- **Verdict:** compare drivers or adapters on channel 165 here, not on 36.

### 2026-12-24 the Steam Deck's built-in RTL8822CE as the ground, farther away and across channels (`now_link`, camera on channel 140)

- **Why:** the entry above is near field only. Asked by the operator, to judge the card as a supported ground.
- **Setup:** the same camera, Deck and two adapters, `main` dd4b338 (devourer `92cab87`), one run after the other, MCS1 towards the ground. "Heard at" is the median of the camera's `health.rssi_dbm`. The channel changes are synced jumps (D32) with the camera's key, 140 → 36 → 140 twice.
- **Results,** 15 to 24 s a run, the jump runs 74 s:

  | Place, `--txpwr-qdb` | Ground | Runs | Heard at, dBm | Receipts missed | Video frames lost |
  |---|---|---|---|---|---|
  | Near, −127 | RTL8822CE | 2 | −52, −53 | 1.2, 1.0 % | 0.17, 0.14 % |
  | Near, −127 | RTL8812BU | 2 | −49, −50 | 1.1, 1.5 % | 0.01, 0.02 % |
  | Near, −127, four jumps | RTL8822CE | 1 | −53 | 1.7 % | 0.16 % |
  | Near, −127, four jumps | RTL8812BU | 1 | −51 | 2.1 % | 0.05 % |
  | Other room, −127 | RTL8822CE | 8 | −84 to −91 | 65, 13, 21, 21, 10, 12, 24, 1.0 % | 0.06 to 0.28 % |
  | Other room, −127 | RTL8812BU | 4 | −78 to −82 | 2.8, 4.0, 2.5, 1.0 % | 0.05, 0.92, 0.01, 0 % |
  | Other room, 0 | RTL8822CE | 3 | −79 to −81 | 1.2, 1.2, 1.0 % | 0.19, 0.14, 0.09 % |
  | Other room, 0 | RTL8812BU | 1 | −68 | 0.7 % | 0 % |

  All eight jumps held, the link stayed up, the longest gap was 0.29 s with either card.
- **Raw logs:** `bench/logs/2026-12-24-deck-8822ce-vetting/` (`sum.py`, `cams.py`).
- **Counterpart:**
  - The RTL8822CE was heard mostly 7 to 12 dB weaker than the RTL8812BU from the other room at the same setting, 2 dB in one pair. The next entry has a cause for part of it.
  - One run each at −60, not in the table: 35 % of the receipts missed with the RTL8822CE, 2.8 % with the RTL8812BU.
  - It loses a little of the video everywhere, near and far; the RTL8812BU mostly does not. Issue #120, the cause: 2026-12-30.
  - The first of its runs in the other room was down for 5 of 19 s. The Deck and its adapters were replugged and restarted between runs, so places are not exactly equal. Three RTL8812BU runs did not start, for a changed USB port.
- **Verdict:** works from the next room at normal power, not reliably at the lowest. One Deck, one card.

### 2026-12-24 the RTL8822C's 5 GHz power from its efuse (devourer #645, not vendored): RTL8822CE and RTL8812CU

- **Why:** devourer sets a flat power index of 40 for this chip. The Deck's card is calibrated at 76 to 84.
- **Loss over power:** the RTL8822CE sends each frame once, no ACK (1400 B, 1000 a second, channel 165), to an RTL8812BU in another room; 2590 to 5230 frames a cell. `now_bench` with a trial patch (`now_bench-sweep.patch`):

  | Under the calibrated index | MCS3 | MCS4 | MCS5 | MCS7 |
  |---|---|---|---|---|
  | 0 | 99.7 % | 39 % | 0 % | 0 % |
  | −12 (3 dB) | 100 % | 99.7 % | 12 % | 1 % |
  | −24 (6 dB) | 99.9 % | 99.4 % | 98.6 % | 19 % |
  | −36, about the old level | not run | 96.5 % | 97.7 % | 11 % |

  A second RTL8812BU agreed on the zeros, but got only 51 % at MCS5 and 52 % at MCS4 at −24, for a reason not found. So #645 stays 24 steps under the calibration.
- **An RTL8812CU** on the PC, close by, MCS5: 97.2 % at the old level, 97.7 % at the new and 98.3 % at the full index on channel 36; 97.1, 97.4 and 97.4 % on 165. The new level came in about 3 and 5 dB stronger. The same receiver took these at −33 to −38 dBm, so the RTL8822CE's zeros at −46 dBm are not receiver overload. Its missing PA linearisation (DPK) is the likely cause, an inference.
- **On the camera's link,** #645 against the present driver, power 0, 16 s a run, from a room farther away:

  | Driver | Heard at, dBm | Receipts missed | Video frames lost |
  |---|---|---|---|
  | #645 | −81, −86, −86 | 6.1, 0.9, 1.3 % (47 of 1715) | 0.16, 0.07, 0.12 % |
  | `92cab87` | −84, −88, −89 | 1.0, 1.8, 1.5 % (25 of 1750) | 0.13, 0.04, 0.11 % |

- **Live power steps** on that link from the other room, before the margin was in: 0, −20, −40, −60, −80 qdB read −62, −67, −72, −78, −84 dBm with the RTL8822CE; the RTL8812BU −69, −74, −79, −82, −82.
- **Four channel jumps** with the card's calibration followed, near by: held, 2.0 % of the receipts missed, 0.26 % of the video lost.
- **Ten minutes,** #645 near the camera at −127 qdB: up 594 of 594 s, 133 of 23679 receipts missed (0.6 %), 613 of 478414 video frames lost (0.13 %), longest gap 58.5 ms. The present driver's ten minutes, in the entry of the first camera runs above: 0.6 % and 0.13 %. At that setting both send at index 0, so this shows no harm, not a gain, and the video loss stays.
- **Raw logs:** `bench/logs/2026-12-24-deck-8822ce-vetting/` (`dist/`, `cu/`, `dist.py`, `cams.py`).
- **Counterpart:**
  - A stronger signal is shown, fewer losses are not: #645 missed more receipts, all of the excess in one run in which the signal dropped to −89 dBm for a while.
  - The 6 dB rest on one card, one channel and mostly one receiver. The RTL8812CU did not need them.
  - At the full index without the margin this card was heard about 11 dB stronger than today. Do not quote that for #645.
  - Not measured: heat, current draw, an RTL8812CU over distance, 40 MHz.
- **Verdict:** #645 is worth taking once merged, 2 to 5 dB. Nothing is vendored yet.

### 2026-12-26 how late the other adapter's copy is (CV610 RTL8733BU → two RTL8812BU on one PC, near field, ground muted)

- **Why:** without parity, video behind a gap waits for the ear's copy (`kEarHoldUs`). How long it has to was a guess.
- **How:** `now_link --mute --ear` with a line for each video frame an adapter handed over (counter, adapter, host time), camera on channel 60, about 810 frames a second with parity on, −32 dBm. For every frame N: had the first adapter missed it, how long after its N+1 would the other's N have come? The adapters sit on two USB controllers. The first 3 s of a run are left out; the table says how much was evaluated.

  | Main, ear | Evaluated | The one that misses it | Copy late at all | Median | 99 % | Most | Over 5 ms, of all |
  |---|---|---|---|---|---|---|---|
  | USB 3, USB 3 | 20 s | main | 1.5 % | 0.01 ms | 0.04 ms | 0.04 ms | 0 |
  | | | ear | 1.4 % | 0.01 ms | 0.03 ms | 0.06 ms | 0 |
  | USB 3, USB 3, the other way round | 20 s | main | 1.2 % | 0.01 ms | 0.03 ms | 0.37 ms | 0 |
  | | | ear | 1.2 % | 0.01 ms | 0.04 ms | 0.04 ms | 0 |
  | USB 3, USB 2 | 9 s | main | 47 % | 0.15 ms | 0.74 ms | 0.78 ms | 0 |
  | | | ear | 0 | | | | 0 |
  | USB 3, USB 2, 12 busy loops on 12 cores | 10 s | main | 46 % | 0.17 ms | 2.6 ms | 7.5 ms | 0.05 % |
  | | | ear | 2.7 % | 0.55 ms | 12.3 ms | 13.5 ms | 0.22 % |

- **Raw logs:** `bench/logs/2026-12-26-ear-late/` (`a.txt` to `f.txt`, `an.py`, the patch). The table is `b`, `c`, `d` and `f`; `a` and `e` are shorter runs of the same as `b` and `d` (at most 0.07 and 0.81 ms).
- **Counterpart:**
  - Worked out from frames both heard. Really late were 0 to 1 frames a run: with this signal almost none is missed.
  - Not measured: a weak signal, both on one controller, other chips, a phone, a ground that transmits.
- **Verdict:** 5 ms cover an ear at USB 2 with a wide margin and a loaded PC almost always. 1 ms would do on an idle one.

### 2026-12-27 MT7921 and MT7922 (PCIe) as the ground (`now_link`, near field)

- **Why:** waybeam-sdr #119: these cards without their kernel driver, as far as this link needs it.
- **Setup:** an MT7921 in a Radxa X2L and an MT7922 in the bench PC, both `--adapter pci:`, bound to vfio-pci, with devourer's branch `mt7921-ack` (on master with OpenIPC/devourer#660 at the end; not vendored). The camera end is an RTL8812BU with a made-up video source, −127 qdB, STBC. Ground at its lowest power, 16 dB under its own. Tunnel load: 1 kB pings, 50 a second. The control is an RTL8812BU as the ground, at the same place.
- **Against the control:** channel 149, 40 s, 800 datagrams of 1300 B a second, one after the other. The second run of each card is the final build, an hour after its control. The camera reached rung 5 each time.

  | Ground | Video datagrams | Pings | Ping, mean / max ms | Receipts the camera missed |
  |---|---|---|---|---|
  | MT7922 | 22 400 of 22 400 | 1469 of 1469 | 3.2 / 20 | 6 of 1389 |
  | MT7922, final | 22 400 of 22 400 | 1470 of 1470 | 3.1 / 21 | 2 of 1388 |
  | RTL8812BU there | 22 400 of 22 400 | 1454 of 1454 | 3.5 / 16 | 2 of 1401 |
  | MT7921 | 22 400 of 22 400 | 1464 of 1464 | 3.1 / 16 | 5 of 1353 |
  | MT7921, final | 22 400 of 22 400 | 1461 of 1461 | 3.0 / 15 | 15 of 1397 |
  | RTL8812BU there | 22 400 of 22 400 | 1455 of 1455 | 3.5 / 15 | 9 of 1387 |

- **Longer and larger,** both cards at once, no control, builds from earlier that evening:

  | Ground | Video datagrams | Pings | Ping, mean / max ms | Receipts the camera missed |
  |---|---|---|---|---|
  | MT7922, channel 36, 4 min, 1300 B | 190 384 of 190 400 | 11 746 of 11 746 | 3.4 / 84 | 257 of 9800 |
  | MT7921, channel 149, 4 min, 1300 B | 190 400 of 190 400 | 11 708 of 11 708 | 2.7 / 9 | 166 of 9777 |
  | MT7922, channel 36, 56 s, 2200 B | 19 797 of 19 800 | 2244 of 2244 | 10.6 / 121 | 183 of 2024 |
  | MT7921, channel 149, 56 s, 3700 B | 11 440 of 11 440 | 2252 of 2252 | 2.9 / 13 | 34 of 1979 |

- **A nearly full channel:** channel 36, 7.9 Mbit/s of 2200 B at rung 1, 24 s, in turns:

  | Ground | Pings lost | Longest ping, ms | Receipts the camera missed |
  |---|---|---|---|
  | RTL8812BU | 1 of 681, 10 of 680 | 46, 75 | 20 and 39 of 761 |
  | MT7922 | 0 of 684, 0 of 684 | 132, 61 | 21 and 26 of 761 |

- **Scan, jump, a camera that dies** (both cards): a scan of 25 channels took 9.6 s (MT7922) and 10.2 s (MT7921) and found the camera; a jump to 153 and back; the camera killed and started again. 40 of 40 pings before and after each.
- **What it took:**
  - The camera missed 475 of 921 receipts of the MT7922 at first (`l3`), 37 of 855 of the MT7921 (`l1`). At the usual AIFS of 43 (D47) the card's next frame met the camera's. Its ACK takes 28 or 32 µs, and the camera, set to 25, waits as long as for one at 6 Mbit/s, 44 µs (D48), so counted from the end of a video frame this ground was 12 to 16 µs early. That is inferred from the frame times in `cap.500`. `src/radio.cpp` gives it 61, and adds the same 18 to `--aifs` and `--range-km`, which then end at 133 µs and 12 km.
  - One run of an early build (`l5`) lost nearly everything the ground sent, 65 of 751 pings came back: the MT7922 sent its RTS to `00:00:00:00:00:00`. devourer's branch gives the chip an entry for each peer.
- **Raw logs:** `bench/logs/2026-12-27-mt7921-ground/` (`e*` the final build, `c*` the one before and the controls, `g*` 4 min, `f*` large, `p*` full channel, `v*` scan and jump, `l*` early builds; `ctlr.py` summarises). The counts are the end's own, from `/health` once before it stops, not recounted from the per-second lines.
- **Counterpart:**
  - No chip lifetime (D20), so ground only, like the MT7612U. ACK timeout fixed; `--fast-ack` refused; the ACKs go at 12 or 24 Mbit/s whatever the flag says. RX filters inert (D24), no busy airtime in a scan. The FCS is stripped, so every frame counts as `unverified`.
  - A first visit to a channel took up to 0.53 s, so a scan is slower.
  - The MT7922 opens each acknowledged frame with RTS, about 14 dB stronger than the data: `--txpwr-qdb` does not reach it. A camera that is gone costs it about 7 ms of air per frame (29 RTS, then the 8 tries).
  - One card of each kind. No real camera, no range, no other camera chip than the RTL8812BU, no `now_link` killed on these cards.
  - CI builds without `NOW_PCIE` and against the vendored devourer, so it never compiles the part of `src/radio.cpp` that opens these cards.
- **Verdict:** works as a ground at near field. Against an RTL8812BU at the same place the differences are within what single runs can tell. D10: ground only, ruled 2026-12-27.

### 2026-12-28 vendored devourer `bb6fb56`: MT7921 and RTL8812BU as the ground (`now_link`, near field)

- **Why:** the vendored tree now has the MT7921 / MT7922 backend, so that a `NOW_PCIE` build needs no other devourer (#127). A smoke test of the move.
- **Setup:** as on 2026-12-27: channel 149 (empty before), 40 s each with 28 s of video (800 datagrams of 1300 B a second) and 30 s of 1 kB pings, 50 a second, both ends at -127 qdB. Camera: the bench PC's RTL8812BU. Ground: the MT7921 in the Radxa X2L, then the RTL8812BU there.

  | Ground | Video datagrams | Pings | Ping, mean / max ms | Receipts the camera missed |
  |---|---|---|---|---|
  | MT7921 | 22 400 of 22 400 | 1464 of 1465 | 3.0 / 16 | 3 of 1396 |
  | RTL8812BU there | 22 400 of 22 400 | 1452 of 1452 | 3.4 / 12 | 7 of 1357 |

- **Builds:** `ctest -L now` 32 of 32, with `NOW_PCIE` on and off. The camera's `now_link` (`NOW_CAMERA`) cross-builds: 2.34 MB stripped for the CV610, 2.35 MB for the SSC338Q.
- **Raw logs:** `bench/logs/2026-12-28-devourer-bb6fb56/`.
- **Counterpart:** one run each. The counts are the ends' own from the last full report (35 s) and the totals of ping and the receiver, not recounted from the per-second lines. The camera heard the MT7921 at -65 dBm and the RTL8812BU at -53, and retried 4 and 55 frames. Not repeated on the MT7921: scan, jump, a camera that dies, frames over 1300 B, a full channel, more than 40 s (2026-12-27, with devourer's branch before its review). Not run with this tree: the MT7922, the RTL8812CU and RTL8822CE (whose STBC frames are 1 to 12 dB louder now, `third_party/README.md`), the RTL8733BU, the RTL8812EU, the RTL8812AU, the MT7612U, a real camera (the camera's build was not run).
- **Verdict:** nothing speaks against the move on the two chips run.

### 2026-12-30 one forged frame, a jump and a camera restart (`now_link`, RTL8812CU ↔ RTL8812BU, near field)

- **Why:** WIRE §7.8 and the changed TX locking (#129), so far only simulated.
- **Setup:** both adapters on the bench PC, channel 36, −127 qdB, heard at −50 and −56 dBm, 800 datagrams of 1300 B a second. The camera is a bench build that sends one copy of its last video frame, and later one of its last receipt, with the counter 2³⁰ higher. "Control" is the ground from `main` (`bc0ea76`).

  | Run | Ground | Datagrams | Forged video / receipt at | The ground's link after them |
  |---|---|---|---|---|
  | `b-main`, control | RTL8812BU | **11 055 of 20 000** | 14 s / 22 s | no video from 14 s on; down about 2 s after the forged receipt, until the camera stopped |
  | `a-pr` | RTL8812BU | 19 968 of 20 000 | 14 s / 22 s | up |
  | `c-pr-swap` | RTL8812CU | 19 969 of 20 000 | 14 s / 22 s | up |
  | `e-final` | RTL8812BU | 16 768 of 16 800 | 12 s / 18 s | up |

  In the control the camera's chip got its ACKs all along: 20 000 sent, 0 lost, while the ground dropped 8988 as duplicates.
- **Jump and restart** (`d-jump`): 36 → 44 → 36 by `/jump`, video running, both ends committed both times; the camera killed and started again. 25 600 of 25 600.
- **Saturated, MCS4, 12 s each** (`now_bench`), goodput received on `main` / with the change: RTL8812CU → RTL8812BU 20.5 / 20.4 Mbit/s, back 20.0 / 20.2.
- **Raw logs:** `bench/logs/2026-12-30-pr129/` (`run.sh`, `jump.sh`; `forge-radio.cpp` is the forging camera's `src/radio.cpp`). The table's datagrams are the receiver's own count of unique ones.
- **Counterpart:**
  - One run of each, one place, no real camera, no range; the ear is in the next entry. `a-pr` and `c-pr-swap` ran before the last review fixes, the rest with them.
  - Each forged video frame cost 31 or 32 datagrams, and it is delivered itself. A steady attacker still stops the video (ARCHITECTURE §9).
  - `a-pr` had a latency of 33 ms at the 99th percentile, `e-final` 3.9 and the control 4.0; the PC was compiling for other work during `a-pr`. The likely cause, not proven.
  - The saturated sender lost 16 to 18 % on both builds: its queue is full, so frames wait out the chip's 68 ms lifetime.
  - Not run: a radio that stops taking frames.
- **Verdict:** the resync works on air at one ground adapter, and nothing speaks against the locking change.

### 2026-12-30 a jump with a lossy uplink, and the MT7922 as the ground with an ear (`now_link`, near field)

- **Why:** the two cases the entry before leaves out: what the jump fix (#129) is for, and WIRE §7.8 with two adapters. Also the MT7922 with the vendored devourer, not run since the move to it.
- **Setup:** as before: bench PC, channel 36, −127 qdB, 800 datagrams of 1300 B a second.
- **The jump** (`g-lossy-*`): RTL8812CU camera, RTL8812BU ground, no video, no RC. A bench build of the ground does not send 30 % of its receipts. One jump 36 → 44 a run, `main` (`bc0ea76`) and this branch in turns:

  | Both ends | Jumps | Ground | Camera |
  |---|---|---|---|
  | `main` | 4 | reverted, 4 of 4 | committed, 4 of 4: **split each time** |
  | this branch | 4 | committed, 4 of 4 | committed, 4 of 4 |

- **One forged video frame at 11 s, one forged receipt at 17 s,** the MT7922 (`pci:`) as the ground:

  | Run | Camera | Ear | Datagrams | Sent before the link was up | Lost at the forged frame |
  |---|---|---|---|---|---|
  | `h-mt-alone` | RTL8812CU | none | 15 169 of 15 200 | 0 | about 30 |
  | `i-mt-ear-bu` | RTL8812CU | RTL8812BU | 15 114 of 15 200 | 102 | about 30 |
  | `j-mt-ear-cu` | RTL8812BU | RTL8812CU | 14 007 of 15 200 | 1184: the video began before the ground was up | about 30 |

  The link stayed up after both. Beside the forged frame itself, no datagram came twice.
- **Jump 36 → 44 → 36 with video, then a camera restart,** the MT7922 as the ground, RTL8812CU camera:

  | Run | Build | Ear | Lost at the first jump | At the second |
  |---|---|---|---|---|
  | `l-mt-ear-jump-main` | `main` | RTL8812BU | 72 | 0 |
  | `k-mt-ear-jump`, `m-mt-ear-jump` | this branch | RTL8812BU | 70, 70 | 0, 0 |
  | `n-mt-jump-noear` | this branch | none | 80 | 0 |

  All jumps committed at both ends. The loss is the card's slow first visit to a channel (2026-12-27), here about 0.1 s, the same on `main`; the ear retunes with it and does not cover it. An RTL8812BU ground lost none (`d-jump`).
- **Raw logs:** `bench/logs/2026-12-30-pr129/` (`lossy.sh`, `ear.sh`, `ear2.sh`). Datagrams are the receiver's unique ones; losses at a jump are the camera's `tx.lost`, at a forged frame the dip in the per-second lines.
- **Counterpart:**
  - Few runs, one place, no real camera, no range. The dropped receipts are chosen at random by the program, not lost on the air, where losses come in bursts.
  - The ear heard nearly all that the main adapter did (15 to 18 datagrams by the ear alone, or none), so a lagging or deaf adapter during a forged frame is still only simulated.
  - The card's Wi-Fi is gone during a run and came back within 10 s after it.
- **Verdict:** the jump fix does on air what it did in the simulation. The resync works with an ear. Nothing speaks against the MT7922 as a ground with the vendored devourer.

### 2026-12-30 `main` `ca2de13` on a camera (CV610 .142, RTL8733BU → RTL8812BU, and → MT7922 with an ear)

- **Why:** #129 had run on no camera.
- **Setup:** the CV610 with its live venc video (auto, 50 fps, FEC of venc), channel 60, the bundle for `hi3516cv6xx_lean` installed over the one of 2026-12-23; conf, key and state kept. Camera and ground at −127 qdB, near field, heard at −46 to −53 dBm. The ground is the same `ca2de13` build in every run. Pings of 1 kB, 50 a second, through the tunnel.

  | Run | Camera | Ground | Video packets captured | Missing after the start | Pings back |
  |---|---|---|---|---|---|
  | `a-old`, 30 s | 2026-12-23 build | RTL8812BU | 16 136 | 0 | 914 of 914 |
  | `b-new`, 30 s | `ca2de13` | RTL8812BU | 16 167 | 0 | 927 of 927 |
  | `c-new-jump`, 42 s, jumps to 100 and back | `ca2de13` | RTL8812BU | 23 456 | 0 | 1491 of 1494 |
  | `d-mt-ear-jump`, 46 s, the same jumps | `ca2de13` | MT7922, ear RTL8812BU | 24 729 | 47, at the first jump | 1688 of 1703 |

  Missing is by RTP sequence, after FEC, which rebuilt 4 packets in `c` and none elsewhere. The link was up in every second. All jumps committed on the ground.
- **The rate climbs from rung 1 in each run:** rung 5 from second 13, 13, 5 and 18, and held from there. `c` jumped at rung 5; `d` made its first jump at rung 4.
- **Each jump stops the picture,** which the packet count does not show. 50 fps outside them.

  | Jump | Longest gap between video packets | Frames skipped with no gap in the sequence | Audio packets missing (20 ms each) |
  |---|---|---|---|
  | `c`, to 100 | 0.21 s | 6 | 10 |
  | `c`, back to 60 | 0.28 s | 8 | 11 |
  | `d`, to 100 | 0.49 s | 14 | 16 |
  | `d`, back to 60 | 0.25 s | 6 | 9 |

  The skipped frames never got a sequence number; probably venc dropped them while `now_link` held its socket (D37), not proven.
- **Lost datagrams at the camera** (`tx.lost`, parity included, over the process's life): 0, 0, 2, and 64 of which 62 in `d`.
- **Lost pings:** in `c` 2 as the ground starts and 1 at the second jump. In `d` 1 at the start, 13 expired in the ground's own queue at the first jump, 1 not placed. The camera counts one refused tag in `c`, which fits a ground that has just restarted (WIRE §7.6).
- **After a crash** (SIGSEGV by hand): `wbn_rc`, `wbn_venc` and `wbn_set` ran again within 5 s each. The settings page and its CGI answer. Done by hand; the restarts are not logged.
- **Raw logs:** `bench/logs/2026-12-30-cv610-ca2de13/` (`cam.sh`, `mt.sh`, `gaps.py`, `settings-page.json`). The installer's output was not kept. Packets and gaps are from the capture of `--video-out`.
- **Counterpart:**
  - One run of each, near field, 46 s at most. No range, no fade, no RC or serial port in use, no recording, no setting changed from the page or from the ground.
  - **A ground start still lets old frames through.** `a-old` and `d` forward a few packets 0.64 s old, then miss 409 and 414 packets and 30 of audio. It is the ground's side (the same build in all four), and looks like the backlog of 2026-11-22, here from the RTL8812BU: the one-time drain at the start took 37 and 35 frames in `b` and `c`, where nothing is missing, but 21 in `a-old`; in `d` 33 frames came from the ear alone in the first second. That the drain runs too early is inferred, not timed. Only at a ground start, and `rx_lost` stays 0. Not fixed.
  - The 47 fit the MT7922's slow first visit to a channel (the entry before): `c` lost none, though at another rung. Longest ping 279 ms (`c`) and 500 ms (`d`), at a jump.
  - The installer had no room for two copies of `now_link` on this camera and replaced it in place: power lost in those seconds leaves the camera without it.
  - Not run: a radio that stops taking frames, a forged frame, an SSC338Q or a Maruko.
- **Verdict:** nothing speaks against `ca2de13` as the CV610's build, in one short near-field run of each kind. The ground's start drain is worth a fix of its own.

### 2026-12-30 issue #120 again: the Deck's RTL8822CE still loses 0.13 % (CV610 .142 RTL8733BU → RTL8822CE, control RTL8812BU)

- **Why:** the operator doubted that #120 still holds. The vendored devourer went from `92cab87` to `bb6fb56` since, with changes to this chip's coex and TX power.
- **Setup:** the CV610 (`ca2de13`, auto, live video), channel 60, both ends at −127 qdB, near field. The Deck's own card under devourer's runner, view-only, with `main` `ca2de13` ("new") and with the build of 2026-12-24 ("old"). Control: an RTL8812BU on the bench PC. Lost is the camera's `tx.lost` over the frames it asked an ACK report for, link up, first and last second or so left out.

  | Ground | Runs | Video frames lost | Receipts missed |
  |---|---|---|---|
  | RTL8822CE, new | 45 s, 1 | 52 of 33 922, 0.15 % | 1.4 % |
  | RTL8822CE, new, a bad start | 45 s, 1 | 127 of 33 613, 0.38 % | 34 % |
  | RTL8822CE, new, Bluetooth off | 45 s, 2 | 81 of 68 226, 0.12 % | 0.8, 0.9 % |
  | RTL8822CE, old | 45 s, 2 | 88 of 68 946, 0.13 % | 1.3, 1.1 % |
  | RTL8812BU on the PC | 45 s, 2 | 8 of 66 536, 0.01 % | 0.6, 1.8 % |
  | RTL8822CE, new | 14 s, 8 starts | 99 of 68 316, 0.14 % | 1.0 % |
  | RTL8822CE, old | 14 s, 8 starts | 85 of 69 883, 0.12 % | 3.4 %, one bad start in it |

- **Not the cause:** Bluetooth powered on or off; the driver's change. The losses do not follow the driver's 2 s tick (folded at 2 s, all six 45 s runs as by chance; the camera's counters move once a second, so a finer pattern is not excluded).
- **Cause found the same day: the next entry.** Its two findings that this entry had open: the losses do follow a rhythm, 102.4 ms, and the start dependence is where that rhythm falls against the camera's own pause.
- **It depends on the start:** the eight new starts lost 9 to 15 frames each, the old ones 2, 13, 14, 30, 0, 7, 5 and 14. 0 of 8883 where about 11 are due is not chance. What differs between starts: answered in the next entry.
- **A bad start, new here:** in 2 of 23 starts, one on each build, the camera missed 34 and 22 % of the receipts from the first second to the last, at the same −51 dBm as in the good ones; the video loss was 2 to 3 times the usual and the rate stayed at rung 1 in the long one. A new start cleared it.
- **Raw logs:** `bench/logs/2026-12-30-deck-8822ce-120/` (`go.sh`, `on-deck.sh`, `sum.py`, `phase.py`, `series.txt`, `starts.txt`).
- **Counterpart:**
  - The control stood in another place and heard the camera at −51 dBm, the Deck at −62. December's control was on the Deck itself and showed the same gap.
  - One Deck, one card, near field. Bluetooth had nothing connected.
  - The rate moved between rungs, so runs are not equal in frame sizes. The link was never down, and the FEC rebuilt most of what was lost.
- **Verdict:** #120 stands. The bad start weighs more than the 0.13 %: it holds the video at the lowest rate until `now_link` is started again.

### 2026-12-30 issue #120, the cause: the RTL8822CE sends about 5 ms of its own every 102.4 ms; upstream devourer 001e0f7 ends it

- **Why:** the operator asked for the cause of #120 in the driver, or something we control, with the beacon function left on.
- **Setup:** as in the entry above: CV610 (`ca2de13`, RTL8733BU, auto, live video), channel 60, −127 qdB, near field, starts of 20 s, the arms taken in turn. The Deck ran a scratch copy of the driver that logs every frame with the chip's clock (first table), then ordinary builds (second table). An RTL8812BU on the PC listened, receive only.
- **What happens:** the driver turns the beacon function on at bring-up with the vendor's 3.2 ms TBTT hold time and leaves the beacon queue enabled (`0x0420` bit 22), though this link never loads a beacon. At nearly every TBTT of the idle 100 TU timer, sometimes a few ms late, the RTL8822CE then airs something of about 5 ms: the gaps in what it heard are 5.5 to 6.3 ms, a frame's time included. It hears nothing meanwhile, and the camera defers or burns its airings into it; a frame with all eight in there is lost.
- **Seen by the third radio:** strong damaged frames, most of them at the Deck's level (58/58, its receipts 59/60, the camera 57/45) and in those milliseconds of the grid: 47 to 121 in a good start of the vendored driver that lost video, 15 in one that lost none. Gone with the beacon queue off and with `001e0f7`; the other three settings below were judged by the Deck's own frame log only. What the card sends was not decoded.

  | Deck's setting, diagnostic copy | Starts | Video frames missing at the Deck |
  |---|---|---|
  | as vendored | 18 | 461 of 288 101, 0.16 %; 112 of them in two bad starts, 0.14 % without |
  | beacon queue off (`0x0422` bit 6), beacon function on | 6 | 0 of 95 971 |
  | hold time zero (`0x0540` [19:8]) | 6 | 0 of 95 742 |
  | station form by registers | 6 | 2 of 95 679, both in a bad start |
  | `SetStationIdentity` in place of `SetAckResponder` | 6 | 0 of 95 888 |

  | Deck's build, ordinary | Starts | Camera's `tx.lost` |
  |---|---|---|
  | vendored `bb6fb56` | 2 | 33 of 24 382, all in one start |
  | upstream `001e0f7` | 6 | 0 of 73 241 |
  | upstream `001e0f7`, beacon queue off as well | 6 | 0 of 71 638 |

- **Upstream has it already:** OpenIPC/devourer #689, merged 2026-12-30, sets the hold time to zero while no beacon is armed (Jaguar2 and Jaguar3), for the pause it put into the sender's own queues; it lists the RTL8822CE as unmeasured. #687 does it for the RTL8733B. Turning the beacon queue off on top changed nothing we could measure, so no PR was made.
- **Why starts differed:** the camera pauses its own sending for 3.2 ms in every 102.4 ms, the same hold time on the RTL8733BU. In the three vendored starts with a frame log or a listener that lost next to nothing (`c1-base-1`, `m1-base-1`, `v1-ven-2`) the two pauses overlapped.
- **Not a cure:** the beacon function off (`0x0550` bit 3) stops ACKs and unicast reception after 0.2 s, so its "0 lost" was a dead link. Beacon interval `0xffff` only makes the event rare: the first one comes after 67 s, the starts lasted 20 s.
- **RTL8812CU on the PC (USB), three starts each, 13 s of video in each:** no such bursts. Missing by the ground's frame log: as vendored 5 of 32 609, beacon queue off 0 of 32 510, `SetStationIdentity` 4 of 32 648. The camera's `tx.lost` was 631 to 680 a start (the last counterpart). The same register bit is set there; why only the PCIe card sends is open.
- **Bad starts, a separate fault, still open:** 5 of 124 starts on the Deck today. Left out of the 124: 11 starts without the camera's log, 4 with the beacon function off, 3 with carrier sense off, 3 on channel 48.
  - In the three with the chip's counters logged the receiver triggered about 1 200 to 1 800 times a second on nothing it could decode, from start to end (good starts: 5 to 25 where counted again).
  - The PC heard one of them (`f1-base-1`): it missed 39 % of the receipts, as the camera did, and heard several times the damaged frames, many of them the camera's. So the Deck sends over the video.
  - Carrier sense switched off gives the same loss of receipts (39 to 45 %) in every start, but few false triggers (30 to 70 a second).
  - Of 5 456 registers logged one separates the bad starts, `0x1710`, a value that grows: 0x6d to 0x101 against at most 0x18. Not explained; a good RTL8812CU reads as high.
  - `001e0f7` does not end them: none in the 12 starts above, one in the three of the next entry.
- **Raw logs:** `bench/logs/2026-12-30-deck-8822ce-120/` (`run-arms.sh`, `pc-arms.sh`, `sniff.sh`; `verdict.py`, `deaf.py`, `hear.py`, `dips.py`; `c2.txt`, `d1-verdict.txt`, `f1.txt`, `v1.txt`, `v2.txt`, `g1.txt`; the change not submitted: `idle-beacon-queue.patch`).
- **Counterpart:**
  - One Deck, one card, near field, 20 s starts. On a quiet channel (48) neighbours' traffic hid whether a burst remains with `001e0f7`.
  - Three of the six `001e0f7` starts had a few strong damaged frames (5 to 34) that bunch on the 102.4 ms cycle more than chance would, over a wider stretch than the bursts; nothing was lost with them.
  - The nine RTL8812CU starts each dropped about 650 packets once, at second 6, when the diagnostic copy reads the whole register map over USB: put down to that, not checked with an ordinary build.
- **Verdict:** #120 is the driver's idle beacon timer, and a devourer bump to `001e0f7` or later cures it on this card.

### 2026-12-30 upstream devourer `001e0f7` under `now_link`: RTL8822CE, RTL8812BU and MT7922 as the ground (near field)

- **Why:** the check before the vendored tree moves from `bb6fb56`, for #120 (the entry above).
- **Setup:** as above: CV610 (`ca2de13`, its own driver unchanged), channel 60, −127 qdB, starts of 20 s, ordinary builds of this repo with `NOW_DEVOURER_DIR` on upstream's tree.

  | Ground | Driver | Starts | Camera's `tx.lost` | Receipts missed |
  |---|---|---|---|---|
  | RTL8822CE, the Deck | `001e0f7` | 2 | 0 of 23 946 | 0.7, 1.2 % |
  | RTL8822CE, a bad start | `001e0f7` | 1 | 7 of 12 529 | 42 % |
  | RTL8812BU on the PC | `001e0f7` | 2 | 1 of 22 414 | 1.0, 1.2 % |
  | RTL8812BU on the PC | `bb6fb56` | 2 | 0 of 23 362 | 0.5, 0.4 % |
  | MT7922 on the PC (`NOW_PCIE`) | `001e0f7` | 2 | 0 of 30 894 | 0.8, 1.1 % |

- **Builds:** `ctest -L now` 33 of 33, with `NOW_PCIE` on (the default on a PC) and off; no warning outside the driver and the system's headers. The camera's `now_link` and `wbn_venc` (`NOW_CAMERA`) cross-build for the CV610 (`now_link` 2.36 MB stripped) and the SSC338Q.
- **Raw logs:** `bench/logs/2026-12-30-deck-8822ce-120/` (`run-arms.sh`, `pc-ground.sh`, `w1.txt`, `deck/pc-x1-*`).
- **Counterpart:** near field, 20 s a start, two or three starts each. No camera ran the new driver: that #687 ends the RTL8733BU's own 3.2 ms pause is upstream's measurement, not ours. The MT7922 has no `bb6fb56` start beside it, and its send bookkeeping changed most. One `bb6fb56` start of the RTL8812BU logged a failed firmware start and one retry. The bad starts of the RTL8822CE stay (this is the sixth of 127 today). Not run: the RTL8812CU, RTL8812EU, RTL8812AU and MT7612U, scan, jump, range.
- **Verdict:** nothing speaks against the move on the three grounds run.

### 2026-12-30 `main` `c77b48e` on a camera (CV610 .142, RTL8733BU): its 3.2 ms pause is gone

- **Why:** #131 (devourer `001e0f7`) had run on no camera.
- **Setup:** the bundle for `hi3516cv6xx_lean`, installed over `ca2de13`; `now_link` and `wbn_osd` changed; conf, key and state did not, by md5 before the install and after the tests. Live venc video, auto, −127 qdB at both ends, near field. Every ground is a `c77b48e` build or the same source.
- **The pause:** the RTL8812BU on the PC, listening on channel 60, saw the camera quiet for 3.0 ms in every 102.4 ms in both starts with `ca2de13`, and in none of four with `c77b48e`. So #687 works here.
- **To the Deck** (RTL8822CE, view-only, `001e0f7`, 20 s starts): `ca2de13` 0 of 24 578 lost in two, `c77b48e` 0 of 46 488 in four, counted in radio frames whose ACK the camera asked for, first and last seconds left out. Its `lost` counter did not move in the whole logs either. No bad start.
- **To the MT7922 with an ear, the camera's key,** channel 60 to 100 and back, 46 s: 38 packets missing, at the first change (47 with `ca2de13` that morning). 1682 of 1700 pings back.
- **Channel changes to the RTL8812BU,** the camera's two programs in turn, the same ground, 60 to 100 and back. Packets missing by RTP sequence within 2.5 s of a change, after FEC. Not counted: 104 to 281 packets at the ground's start in 9 of 11 runs, the backlog of the `ca2de13` entry.

  | Camera | Runs | Changes | Missing, median | Over 30 | Largest | Longest pause in the video, median |
  |---|---|---|---|---|---|---|
  | `ca2de13` | 5 | 26 | 4 | 3 | 238 | 0.31 s |
  | `c77b48e` | 6 | 28 | 10 | 9 | 256 | 0.32 s |

  - Every change committed. The link was down for about a second in one change of each program. After the first two seconds of a run nothing was missing outside the changes.
  - Whether `c77b48e` loses more is open. By rank over single changes p = 0.02, and 0.03 without the first run, which raised the question. The last three rounds alone (18 and 18, made after a look at the first two) give 0.13. Whole runs give 0.04 to 0.55, depending on the statistic.
  - The arms were not equal: `c77b48e` always ran first in a pair, `ca2de13` ran from `/tmp` without the init script, and 6 of its 26 changes came below rung 4 against 1 of 28. At rungs 4 and 5 only, the medians are 10 (`c77b48e`) and 5 (`ca2de13`), p = 0.10.
  - For what we call, the driver differs on the camera in that one register value, and nothing in its channel change.
- **Raw logs:** `bench/logs/2026-12-30-cv610-c77b48e/` (`cam.sh`, `mt.sh`, `ab.sh`, `jumps.py`, `before-install.txt`, `after-tests.txt`); the Deck's and the listener's: `bench/logs/2026-12-30-deck-8822ce-120/` (`y0.txt`, `y1.txt`, `sniff-y0.bin`, `sniff-y1.bin`).
- **Counterpart:**
  - The RTL8812BU heard the camera at −73 dBm in the `j` runs and −64 to −79 in the first (its first antenna; the second is not logged), against −50 that morning, when `ca2de13` lost nothing in two changes. The ground was another build too: `ca2de13` that morning, for the MT7922's 47 as well, `c77b48e` here. So the losses are not pinned on the signal. The drop came before the install (−52 at 11:24, about −70 at 11:45); what moved is not known.
  - Not run: range, RC, a recording, the RTL8812EU or an SSC338Q camera, a crash of a helper.
- **Verdict:** `c77b48e` stays on this camera. The channel changes are worth another look, with either program; a weak signal is a possible cause, not a shown one.

### 2026-12-30 the Deck's bad starts: a bad RX DC calibration; repeating it at low gain ends them (RTL8822CE, RTL8812CU)

- **Why:** the separate fault of the #120 entries: in about 1 start in 20 the RTL8822CE triggers falsely 500 to 2 000 times a second and the camera misses a fifth to two fifths of the receipts, until `now_link` is started again.
- **Setup:** a program that only brings the card up, listens for 0.6 s (1 s in the first run, which had one arm) and stops, again and again (`badstart`), on upstream devourer `001e0f7` with diagnostic changes. Channel 60, the CV610 (.142) sending near by at −127 qdB. Bad: over 400 false OFDM triggers a second. The arms of one run in random order; `bs-5`, `bs-6` and `cu-2` had one arm only.

  | Bring-up, RTL8822CE | Bad starts |
  |---|---|
  | as it is | 24 of 487 |
  | radio tables with a read-back and 1 µs after each write | 5 of 88 |
  | RX DC calibration again, low gain, after the DAC calibration | 0 of 207 |
  | the same, last, after the IQK | 0 of 206 |
  | the same, before the DAC calibration | 1 of 65 |
  | the vendor's form for a skipped DPK (`_rx_dc_cal_8822c`, high gain) | 28 of 65 |
  | radio tables loaded without `0x1c90[8] = 0` | 0 of 64 |
  | the fix, first draft | 1 of 380: over the limit in one reading, normal a second later |
  | the fix, final code | 0 of 380 |

- **The RTL8812CU has it too** (USB, on the PC): 3 of 45 as it is (milder: 545 to 565 a second), 0 of 45 with the calibration last, 15 of 45 with the vendor's high-gain form; the final code 0 of 83, in a run of its own.
- **In a bad start** one receive path is affected, A or B. On the Deck the calibration at low gain ended it live in 24 of 24, nothing done in 0 of 56, the high-gain form in 13 of 27, two more left with a receiver that heard nothing; the synthesizer's, IQ and DAC calibrations, a baseband reset and a retune in none. `0x1710`, the odd register of the #120 entry, counts frames with checksum errors: a symptom.
- **Under `now_link`,** made and ended on purpose in a running link, 4 of 4 starts of 20 s: with the fault 131 of 677 receipts missed (19.4 %) and 1 714 frames sent again, before and after it 16 of 2 669 (0.6 %) and 54 (whole seconds only; the second at each edge is left out, 16.3 % with them). Cut by the driver's clock instead: 18.3 and 0.6 %.
- **Ordinary builds, with the final code and without, in turn, 8 starts each:** the camera's `tx.lost` 0 of 94 478 and 1 of 96 205. No start was bad, so this shows no harm, not the cure.
- **No harm found,** the fix against the same build without it, RTL8822CE and RTL8812CU:

  | | Without | With |
  |---|---|---|
  | Beacons of networks at about −76 to −85 dBm, 165 pairs of starts | 7 595 | 7 599 |
  | The same at the edge, about −87 and −92 dBm | 5 257 | 5 246 |
  | Missing between the two cards, channel 100, 20, 40 and 80 MHz (with: on one end or both) | 0 of 13 200 | 1 of 39 600 |
  | The same at 10 MHz | 3 of 4 400 | 4 of 13 200 |
  | RTL8812CU receiving at 5 MHz, 21 starts each | 46 % on average, 0 to 100 | 59 %, 1.5 to 100 |

  - The first round at the edge was uneven (the Deck 9 % less with the fix, the RTL8812CU 15 % more, p 0.05 to 0.31), so a longer second one was made; the table has both.
  - On channels 36 and 6 the RTL8812CU first heard fewer of the Deck's frames with the fix in 5 of 6 modes (499 against 590 of 600 at worst, 483 against 563 on channel 6), the fix always second. In random order that was gone: channel 100 at 10 to 80 MHz (table), and channel 6, 10 starts per arm and end: no difference by the receiving end's arm (RTL8812CU 582 missing of 11 000 without, 500 with, p 0.14; RTL8822CE 267 and 284). By the sending end's arm the RTL8812CU missed 484 of the Deck's without and 598 with it (p 0.03, one of four comparisons), the Deck 278 and 273.
  - An earlier, shorter 5 MHz run went the other way: the RTL8812CU heard 70 % without the fix (5 slots) and 40 % with it (8 slots, two of them nothing), p about 0.06. With the RTL8812CU's crystal setting moved to 52, 15 starts each: 100 % in all 30. The spread is the crystal offset between the two cards, not this calibration.
  - 5 MHz is poor without the fix too, and 3 of 16 starts of the RTL8822CE there waited 12 s in the IQ calibration, two of them without it. This link does not use 5 MHz.
- **The fix:** OpenIPC/devourer #693, merged 2026-12-30 as `d1c7080`. After review its error path changed a little, not what a start without errors does; that version ran in `n5-2` and `q-3`, not in the counts of bad starts. `third_party/devourer` has it since the bump of the same evening (next entry).
- **Raw logs:** `bench/logs/2026-12-30-deck-8822ce-120/` (`bad.sh`, `arms-sum.py`, `run-arms.sh`, `indphase.py`, `pair.sh`, `pair2.sh`, `pair2n.sh`, `pair2g.sh`, `pair2.py`, `five.sh`, `fivecap.sh`, `weak.py`; `deck/bs-1` to `bs-6`, `cu-1`, `cu-2`, `md-1`, `txonly-*`, `q-*`, `n5-1`, `n5-2`, `wk-*`, `wk2-*`; `ind.txt`, `ab.txt`, `ab2.txt`; sources and patches in `src-bad/`).
- **Counterpart:**
  - Why the calibration inside the radio tables sometimes goes wrong is not known. That what is on the air spoils it at high gain fits all runs, but none was made with the air silent.
  - 0 of 45 against 3 of 45 is no proof on the RTL8812CU (p = 0.24); with the 83 others it is 0 of 128, across runs.
  - A bad start that came by itself was not cured under `now_link`, only the one made on purpose.
  - The rate belongs to the strong sender near by: on channel 36, without the camera's stream, the Deck had 0 bad of 116 starts without the fix (`wk`, `wk2`; p = 0.008 against 24 of 487), the RTL8812CU 1 of 49.
  - One card of each kind, near field but for the weak networks above. The channel changes do not repeat the calibration; whether it holds over one was not measured.
- **Verdict:** the cause of a bad start is the RX DC calibration, and one more at low gain ends it on both cards.

### 2026-12-30 upstream devourer `d1c7080` under `now_link`: RTL8822CE and RTL8812CU as the ground (near field)

- **Why:** the bump that brings #693, the end of the bad starts, into `third_party/devourer`.
- **Setup:** the CV610 (.142, `c77b48e`) on channel 60 at −127 qdB, a view-only ground. Starts of 20 s, 19 of them in link on the Deck and 14 on the PC. On the Deck the old and the new tree in turn. Lost: the camera's `tx.lost` from the first to the last second in link; blind frames are not in it.
- **Builds:** `now_link` from this tree with `NOW_PCIE` on; the old one is `now_link_fin`, `001e0f7`.

  | Ground | devourer | Starts | Lost | Receipts missed |
  |---|---|---|---|---|
  | RTL8822CE, the Deck | `001e0f7` | 4 | 1 of 63 044 | 0.8 to 1.3 % |
  | RTL8822CE, the Deck | `d1c7080` | 4 | 2 of 63 347 | 0.5 to 0.8 % |
  | RTL8812CU on the PC | `d1c7080` | 2 | 1 of 22 270 | 1.1, 2.1 % |

- **Raw logs:** `bench/logs/2026-12-30-deck-8822ce-120/` (`ab3.txt`, `deck/dg-ab3-*`, `deck/pc-v693-*`, `cam-ab3.log`, `cam-v693.log`, `pc-ground2.sh`).
- **Counterpart:** no start was bad with either tree, so this shows no harm, not the cure; the cure's counts are in the entry before. 2 lost against 1 is no difference. The RTL8812CU has no run of the old tree beside it. In the first second of its first start the ground skipped two lost packets (`failed_blocks` 2, not rising after); the camera sent most of that second blind, so the table cannot show it, and the cause is not known. No camera ran this tree. RTL8812BU, RTL8812EU, RTL8733BU, RTL8812AU, MT7612U and MT7922 were not run.
- **Verdict:** nothing speaks against the bump.

### 2026-12-30 hardware ACKs at 5 and 10 MHz: RTL8812BU and RTL8812CU (near field)

- **Why:** the operator asked for a long-range mode, about 1250 kbit/s at 15 fps on a narrow channel. The link stands on hardware ACKs, which had only been used at 20 MHz.
- **Setup:** a scratch build of `now_bench` (channel width from the environment, MCS0 allowed, the RTL8812CU following the carrier offset) on devourer `fix/cfo-track-usb` (PR #695). RTL8812BU `2-1` as role 0, RTL8812CU `7-1` as role 1, channel 100, −127 qdB on both, RSSI −48 and −56 dBm, 1200-byte payload, retry limit 7. Both ends send 60 frames/s, 40 at 5 MHz MCS1 and 20 at 5 MHz MCS0. 8 s with the link up a run, 6 s in the second round.
- **Airings per frame** (1.000 = every frame acknowledged at once), from the TX reports of data frames with the link up, without the unbroken row of failures at the end of each RTL8812CU run, when the RTL8812BU had already stopped:

  | Channel, rate | ACK timeout | RTL8812BU sends | RTL8812CU sends |
  |---|---|---|---|
  | 20 MHz MCS1 | 64 µs | 1.000 | 1.000 |
  | 10 MHz MCS1 | 64 µs, two runs | 1.000, 1.000 | 1.000, 1.000 |
  | 10 MHz MCS1 | 128 µs | 1.096 | 1.000 |
  | 10 MHz MCS1 | 255 µs | 1.000 | 1.006 |
  | 10 MHz MCS0 | 64, 128 µs | 1.000, 1.000 | 1.000, 1.000 |
  | 5 MHz MCS1 | **64 µs, two runs** | 1.136, 1.129 | **6.415, 6.453** |
  | 5 MHz MCS1 | 128 µs, two runs | 1.019, 1.000 | 1.022, 1.000 |
  | 5 MHz MCS1 | 255 µs | 1.000 | 1.000 |
  | 5 MHz MCS0 | 64, 128 µs | 1.000, 1.000 | 1.000, 1.000 |

  At 5 MHz MCS1 and 64 µs not one of the RTL8812CU's 552 frames was ever reported acknowledged, though the peer got nearly all of them.
  After the peer had stopped the RTL8812CU aired a frame up to 8 times, so the count does see a missing ACK.
- **Most video one way** (RTL8812BU to RTL8812CU, `--pps sat`, 128 µs, the receiver's count in full seconds): 9.6 Mbit/s at 20 MHz MCS1, 5.1 at 10 MHz MCS1, 2.7 at 10 MHz MCS0, 2.5 at 5 MHz MCS1, 1.3 at 5 MHz MCS0. So 1250 kbit/s takes about 13, 24, 45, 49 and 93 % of the air, before FEC.
- **Raw logs:** `bench/logs/2026-12-30-deck-8822ce-120/ack/` (`ack1-*`, `ack2-*`), with `ack1.sh`, `ack2.sh`, `acksum.py`, `ackrec.py` (the count from every single report) and the scratch build's changes in `src-bad/nownb-ack.patch`.
- **Counterpart:**
  - 4 frames were lost with the link up, 2 each way, all in the first 5 MHz MCS1 run at 64 µs. With 128 µs or more at 5 MHz, and at 10 and 20 MHz, no frame went without an ACK until the peer stopped (the runs for the most video aside).
  - The source outran the air in the runs for the most video, so most of what it offered expired in the chip. They give the ceiling, not a working point.
  - At 5 MHz MCS0 that also starved the receipts: the receiver's link was down in 3 of the 6 s it still got video.
  - Two more runs, MCS0 at 255 µs, never started: that build still refused MCS0.
  - Short runs, one pair of cards, near field. Nothing here is about range, a weak signal, a camera's chip, or how long a switch of width takes. Why MCS0 at 5 MHz manages with 64 µs and MCS1 does not is not known.
- **Verdict:** hardware ACKs carry the link at 10 MHz as it is, and at 5 MHz with an ACK timeout of 128 µs. D22 is unchanged; 128 µs at 5 MHz would need the operator's ruling. A range mode is possible; whether to have one is the operator's (D11).

### 2026-12-30 what a narrow channel gains in range: RTL8812CU to the Deck, one weak spot

- **Why:** before a long-range mode is designed, the dB that 10 MHz MCS0, 5 MHz MCS1 and 20 MHz MCS0 gain over today's range mode, 20 MHz MCS1. By calculation 6, 6 and 3.
- **Setup:** RTL8812CU on the PC sending, crystal code 54; the Deck's RTL8822CE receiving at its factory code, carried. Channel 100, 1200-byte broadcast frames with STBC, no ACK. Both ends change the mode every 4 s by the clock. In each turn the power goes up and down in 21 steps, up to the index the card is calibrated for (+24 qdB). A step is 0.8 to 1.5 dB, measured from the RSSI in the same run, 22 dB in all; the modes agree. Devourer `fix/cfo-track-usb`.
- **Desk check before** (15 steps, up to 0 qdB): every frame heard in every mode, from the receiver's second turn on.
- **Gain at the point where half the frames are heard,** against 20 MHz MCS1 in the turns around it. One place, the five cycles of 16 s in which the Deck stood still:

  | Mode | Each cycle, dB | Median | Range |
  |---|---|---|---|
  | 10 MHz MCS0 | 4.8, 4.1, 5.4, 5.4, 6.2 | 5.4 | 4.1 to 6.2 |
  | 5 MHz MCS1 | 1.2, 0.5, 4.3, 5.5, 4.1 | 4.1 | 0.5 to 5.5 |
  | 20 MHz MCS0 | 2.2, 3.1, −2.0, 2.4, 2.7 | 2.4 | −2.0 to 3.1 |

  10 MHz MCS0 over 20 MHz MCS0 in the same cycle: median 3.0 dB, 1.0 to 7.3. Where 90 % is heard, the gains over 20 MHz MCS1 are 6.0 dB (3.6 to 6.6) for 10 MHz MCS0, 3.4 (−0.7 to 4.3) for 5 MHz MCS1 and 1.9 (−2.8 to 2.9) for 20 MHz MCS0.

  Left out: the cycle before, still walking, whose two 20 MHz MCS1 turns are 7 dB apart (10 MHz MCS0 would gain about 1 dB there), and the one after, walking again, which has no second turn to compare with (about 2 dB against the one it has).
- **Raw logs:** `bench/logs/2026-12-30-deck-8822ce-120/` (`swp/rg-2.*`, `swp/rg-3.*`, `deck/rg-2`, `deck/rg-3`), with `rngsend.sh`, `rng.sh`, `src-bad/swp.cpp`, `swpfit.py` (`swpfit_check.py`: a true 6 dB comes out as 5.3 to 6.3, without fading inside a turn).
- **Counterpart:**
  - One place and five cycles in a row, so the range is just the lowest and the highest, not a confidence interval. The signal faded by several dB within a turn, which probably spreads the 5 MHz and the 20 MHz MCS0 rows; at 5 MHz the carrier offset may add to it.
  - Read off the receiver's own RSSI at the point of half the frames, 10 MHz MCS0 is only about 2 dB better than 20 MHz MCS1 (−91 against −89 dBm, medians). The two measures do not agree. Why is not known: noise in the reading and counting only heard frames may both play a part. The power steps are taken as the measure because they do not depend on that reading's absolute level.
  - One way, no ACK, no return path, no camera.
- **Verdict:** 10 MHz MCS0 gained 4 to 6 dB by the power steps, about 2 by the RSSI, at one place. 5 MHz MCS1 showed no more (less in 4 of 5 cycles), which five cycles cannot settle. Not enough to build on yet: more places, then the return path.

### 2026-12-30 `--experimental-10mhz`, first run: `now_link` at both ends on the desk

- **Why:** the first run of the 10 MHz trial (ARCHITECTURE §3), before it goes on a camera.
- **Setup:** `now_link` at `6b204af` on both ends of one PC, near field, −127 qdB, channel 100. RTL8812BU `2-1` as the camera (its defaults: AIFS 25, no backoff), RTL8812CU `7-1` as the ground, ACK timeout 64 µs, STBC. For 31 s the camera end was given 225 datagrams a second of 694 bytes, 15 back to back every 67 ms: the shape of 720p at 15 fps with parity, 1250 kbit/s. A 100-byte control datagram went each way ten times a second. One run.
- **Video:** 6975 sent, 6975 delivered, in order. Script to script 17 ms median, 33 ms at the 99th percentile, 57 ms the longest. RSSI −48 and −55 dBm.
- **Airings:** 1.007 a frame from the camera end (6819 reports, none expired, none given up), 1.165 from the ground (310 reports). The ground's channel-busy reading was 44 % while video ran.
- **1500 and 1750 kbit/s:** the same run with 833 and 972 bytes, one each; the trial's cap was still 1250, which only venc would have felt. All 6975 delivered both times.

  | | 1250 | 1500 | 1750 |
  |---|---|---|---|
  | Video, median / 99th percentile / longest | 17 / 33 / 57 ms | 20 / 37 / 63 ms | 23 / 43 / 45 ms |
  | Channel busy at the ground | 44 % | 52 % | 60 % |
  | Airings, camera end / ground | 1.007 / 1.165 | 1.003 / 1.035 | 1.001 / 1.013 |
  | Longest receipt gap | 58 ms | 66 ms | 75 ms |
  | Control from the ground, median, 99th percentile, longest | 1.2, 34 and 35 ms | 37.5, 38 and 42 ms | 42.7, 43 and 44 ms |
- **Raw logs:** `bench/logs/2026-12-30-experimental-10mhz/` (`n1-*`, `n2-1500-*`, `n3-1750-*`), with `near.sh`.
- **Counterpart:**
  - One of the ground's 310 control datagrams was lost after its seven retries, and the ground sent about one in nine again (36 of 310). Its verdict read `degraded` for that second, the camera's for one other (receipts lost).
  - The ground's receipts wait behind a video burst: ten a second came late, with gaps of up to 58 ms instead of 25. The camera end missed 15 of about 1700.
  - A control datagram from the ground can wait out a whole video burst, as the camera's shorter AIFS gives it the air first: up to 42 ms at 1500. RC would too. The medians in that row say little: ten datagrams a second against 15 bursts meet the bursts at the same two points for a whole run.
  - Constant datagrams from a script, not venc's. No RC, no tunnel, no camera chip, no weak signal, both ends on one PC.
- **Verdict:** the trial carries 1250 to 1750 kbit/s near field. What a higher cap costs with a weak signal is not known. The operator chose 1500 for the trial. Next the CV610's RTL8733BU, which has never run this link at 10 MHz.

### 2026-12-30 `--experimental-10mhz` on the CV610 camera: ACKs, then venc's own video

- **Why:** the RTL8733BU had never run this link at 10 MHz, and an ACK that misses the 64 µs would have ended the trial.
- **Setup:** `774e4ce`, run by hand from the camera's `/tmp`, its services stopped meanwhile. CV610 with its RTL8733BU as the camera, RTL8812CU `7-1` on the PC as the ground, near field, −127 qdB, channel 100.
- **ACKs** (`now_bench`, 225 a second of 1042 bytes, one run of 9 s each):

  | Sender | Width, rate | ACK timeout | Airings a frame | Given up |
  |---|---|---|---|---|
  | camera | 10 MHz MCS0 | 64 µs | 1.000 (1285 reports) | 0 |
  | camera | 10 MHz MCS0 | 128 µs | 1.002 (1197) | 0 |
  | ground | 10 MHz MCS0 | 64 µs | 1.001 (2022) | 0 |
  | ground | 10 MHz MCS0 | 128 µs | 1.002 (2022) | 0 |
  | camera | 20 MHz MCS1 | 64 µs | 1.000 (1258) | 0 |

  The camera's first 3 s went out blind, before the ground was up, and are not in these counts.
- **Video:** venc at 720p, 1500 kbit/s with 25 % parity, through `wbn_venc`; a ping through the tunnel five times a second. One run each.

  | | 50 fps (`v1`) | 30 fps (`v2`) |
  |---|---|---|
  | Video datagrams at the ground, missing | 18234, 0 | 7284, 0 |
  | A frame: datagrams, bytes (mean) | 6, 3151 | 7, 5255 |
  | First to last datagram of a frame, median / 99th percentile | 9 / 15 ms | 24 / 28 ms |
  | Airings, camera / ground | 1.001 / 1.279 | 1.009 / 1.108 |
  | Channel busy | 58 % | 56 % |
  | Ping there and back, median / 95th percentile / longest | 8 / 17 / 22 ms | 6 / 14 / 18 ms |
- **Raw logs:** `bench/logs/2026-12-30-experimental-10mhz/` (`a1`–`a5`, `v1`, `v2`), with `camack.sh`, `t10.sh`, `t10-restore.sh` and `vsum.py`.
- **Counterpart:**
  - Two of 190 pings at 50 fps never reached the camera, after seven retries each.
  - At 30 fps the camera missed 121 of the ground's receipts: 39 of them in one second near the start, while venc changed its rate, the rest at about 2 of 40 a second for the whole run. In nearly every such second as many video frames went out twice. Why is not known (the next entry tried one cause). At 50 fps it missed 8. RC is not retried, so there such a miss is a lost RC frame.
  - 15 fps, which the trial was made for, is not possible on this camera: venc runs only its sensor's fixed rates, and the lowest is 30.
  - RSSI −52 to −62 dBm, so no weak signal. No RC. One camera, one ground, a minute or so each.
- **Verdict:** the camera's radio takes the trial, with today's ACK timeout, near field. Open: the missed receipts, then a weak signal both ways.

### 2026-12-30 `--experimental-10mhz`: a longer AIFS at the ground costs receipts

- **Why:** the CV610 missed about 2 of the ground's 40 receipts a second at 30 fps, each with a video frame sent twice. If both ends start together because 10 MHz doubles the preamble, a longer wait at the ground should cure it.
- **Setup:** `now_link` at `774e4ce` on both ends of the PC, near field, −127 qdB, channel 100. RTL8812BU `1-1` as the camera (AIFS 25, no backoff), RTL8812CU `7-1` as the ground, at its own AIFS (43 µs) and at `--aifs 85`, twice each in turn. 30 bursts a second of 8 datagrams of 781 bytes (1500 kbit/s) and 37 control datagrams a second each way, so that no two rates lock; 15 s counted.

  | Ground's AIFS | Receipts missed at the camera end, of 600 | Airings, camera / ground | Ground's frames lost | Control from the ground, median / 99th percentile |
  |---|---|---|---|---|
  | 43 | 0 and 4 | 1.000, 1.001 / 1.000, 1.018 | 0 and 0 | 5 / 20 ms |
  | 85 | 75 and 44 | 1.039, 1.026 / 1.213, 1.133 | 4 and 3 | 5 / 21 ms |
- **Raw logs:** `bench/logs/2026-12-30-experimental-10mhz/` (`w1-*`, `w2-*`), with `near2.sh` and `wsum.py`.
- **Counterpart:** all 3840 video datagrams arrived in all four runs. The camera end was an RTL8812BU, not the CV610, and at 43 µs it did not show the camera's fault, so this does not say what that is. Two runs a value.
- **Verdict:** refuted as a cure: 85 µs is worse. It also means that `--range-km` (D47), which sets just that, cannot be taken over to 10 MHz unmeasured.

### 2026-12-30 RC over `--experimental-10mhz` on the CV610: 6 to 11 % lost beside video

- **Why:** the camera missed receipts at 10 MHz, and RC is sent once, with no ACK (D32), so nothing brings a lost one back.
- **Setup:** `774e4ce` by hand on both ends, as in the CV610 entry above: near field, −127 qdB, channel 100, RTL8812CU `7-1` as the ground (AIFS 43). CRSF RC frames of 26 bytes (102 on the air) at 100 and then 250 a second, with a wrong CRC so that nothing used them, `wbn_rc` stopped. venc's own video. Eleven whole seconds each, one run a row; loss from the gaps in RC's own counter.

  | Link and video | RC a second | Lost | Longest gap, worst / median second | Video frames sent twice |
  |---|---|---|---|---|
  | 10 MHz, no video | 100 | 0 of 1100 | 15 / 13 ms | |
  | | 250 | 6 of 2750 (0.2 %) | 11 / 9 ms | |
  | range mode, 20 MHz, 4000 kbit/s, 50 fps | 100 | 13 of 1100 (1.2 %) | 25 / 20 ms | 19 |
  | | 250 | 22 of 2750 (0.8 %) | 21 / 17 ms | 22 |
  | 10 MHz, 1500 kbit/s, 50 fps | 100 | 117 of 1099 (10.6 %) | 39 / 25 ms | 114 |
  | | 250 | 160 of 2740 (5.8 %) | 39 / 22 ms | 96 |
  | 10 MHz, 1500 kbit/s, 30 fps | 100 | 6 of 1097 (0.5 %) | 52 / 21 ms | 7 |
  | | 250 | 186 of 2748 (6.8 %) | 59 / 21 ms | 113 |
- **Raw logs:** `bench/logs/2026-12-30-experimental-10mhz/` (`rc-*`), with `t11.sh`, `rcsend.py` and `rcsum.py`.
- **What it says:** without video nearly nothing is lost, so it is not the signal. The loss comes with the video, and second by second about as many video frames go out twice as RC frames are lost: the two are on the air at once and spoil each other. The video is sent again, the RC is not. Why this happens at 10 MHz so much more than at 20 is not shown; a longer AIFS at the ground did not cure it on another pair (above).
- **Counterpart:** the range mode loses about 1 % the same way. The 0.5 % at 30 fps and 100 a second is one run that met few bursts, not a better setting. No video was lost in any run. The gaps grow less than the loss: a typical second's longest is 21 to 25 ms against 17 to 20 in the range mode, but the worst is 59 against 25. Near field: a weak signal adds its own losses, and D32's rate step below video does not exist at MCS0.
- **Verdict:** near field RC gets through, with 6 to 11 % lost where it meets the video, and its longest gap, 59 ms, stays under CRSF's failsafe of about 100 ms (operator). By that measure RC's 8 to 12 % of 2026-11-22 was accepted (D32 entry: 150 a second, another camera, longest gap 39 ms). It is weaker proof here: 11 s a case against runs of 45 to 90 s, and a longer gap. This verdict first said "not fit to fly", which was stricter than that measure. Whether the gaps stay under 100 ms on a weak signal is not known, and is the next thing to measure. RC stays as it is (operator).

### 2026-12-30 issue #120, the check: fpvNOW's trial build loses no video on the Deck's RTL8822CE in five minutes

- **Why:** the fix for #120 had run on the Deck only in builds of this repo, not in one of fpvNOW's.
- **Setup:** the `now_link` of fpvNOW `0.4.0-chart` (fpvNOW `7e6a398`, waybeam-now `bdc7fa8`; md5 `8948d97f…`), alone, without fpvNOW's own window, on the Deck's own card under devourer's runner. View-only, but not muted: it acknowledges. CV610 .142 (`c77b48e`, auto, live video), channel 60, −127 qdB at both ends, near field. One start, 299 s; the camera's counts are over 295 s of it, without the first and last two seconds.

  | | Now | This morning, `ca2de13` on the Deck, good starts |
  |---|---|---|
  | Video frames lost, by the camera's `tx.lost` | 0 of 246 812 | 0.12 to 0.15 %, which would be about 300 to 370 |
  | Frames sent again | 157 | not compared |
  | Receipts missed at the camera | 0.6 % | 0.8 to 1.4 % |

- By the ground: up in every second, 0 lost and 0 rebuilt by FEC, longest gap between receipts 60 ms. The camera's chip gave up on none of the 30 844 frames it reported in that window; in the last second, as the ground stopped, on 6. Rate at rung 5 for 286 of 296 s.
- **Raw logs:** `bench/logs/2026-12-30-deck-8822ce-120/` (`ch-1.cam`, `deck/ch-1/`), with `chart.sh` and `sum.py`.
- **Counterpart:** one start, near field, the Deck hears the camera at −64 dBm. The same driver in a build of this repo lost 2 of 63 347 in four starts (the `d1c7080` entry above), so the loss is about nothing, not proven zero. This morning's bad start with `ca2de13` lost 0.38 % and is not in the table. The bad start (6 of 127 with older drivers) is not tested by one start. December's loss in another room was not repeated. The camera changed too since this morning, but a `ca2de13` camera also lost nothing to the Deck in the good starts with devourer `001e0f7` (above; 7 of 12 529 in a bad one).
- **Not in a released fpvNOW yet:** the published 0.4.0 and the 0.3.3 installed on the Deck both build on `ca2de13`, with the old driver. The build tested is from fpvNOW's PR #99, open today.
- **Verdict:** the steady loss of #120 is gone in this build, near field.

### 2026-12-31 `--experimental-10mhz`, a weak signal: the CV610 carried to where 20 MHz gives out

- **Why:** whether 10 MHz reaches further than the range mode with the camera and both ways, and whether RC's gaps stay under CRSF's failsafe of about 100 ms there (operator's measure).
- **Setup:** `b98cd1b` on both ends, the camera's installed in flash and on a battery. RTL8733BU with automatic power, then RTL8812CU `7-1` on the PC at 0 qdB. The ground was built with devourer `e54ce95` (#696 and #697 merged locally), so its crystal followed the camera. Channel 100, 720p through `wbn_venc`: 1500 kbit/s at 94 fps at 10 MHz, 4000 at 20 (range mode, MCS1), there at 50 fps by the datagrams counted (`wbn_venc` holds it, D44). At 20 MHz the crystal stayed at its default. RC-like frames of 26 bytes, 100 a second, `wbn_rc` stopped. The camera stood still; it changed width by an order over the tunnel. Then the power was lowered at both ends in turns of 28 s.
- **Desk before** (60 s each, RTL8812BU as the camera): all 14 400 datagrams with devourer `e54ce95` and with the vendored one. The crystal went from 0x27 to 0x2b in 0.7 s and stayed.
- **At the limit,** by the RSSI at the ground. Video is the share of the usual datagrams a second (805 and 410). First 5 s after the link came up and last 3 s of a turn left out, the same at both ends:

  | Width | RSSI, ground / camera | Seconds | Video | FEC blocks failed | RC lost | RC's longest gap | Seconds with a gap over 100 ms |
  |---|---|---|---|---|---|---|---|
  | 20 MHz | −88.5 / −89.7 | 97 | 88 % | 499 | 35 % | 659 ms | 47 |
  | 20 MHz | −88.0 / −89.5 | 35 | 83 % | 149 | 35 % | 343 ms | 19 |
  | 20 MHz | −87.5 / −88.8 | 35 | all | 1 | 5 % | 100 ms | 0 |
  | 20 MHz, −8 qdB | −89.6 / −91.4 | 10 | 35 % | 122 | 74 % | 441 ms | 9 |
  | 20 MHz, −16 | −87.7 / −90.2 | 10 | 64 % | 33 | 47 % | 259 ms | 7 |
  | 20 MHz, −8 | −86.6 / −87.9 | 10 | all | 6 | 12 % | 95 ms | 0 |
  | 20 MHz, 0 (twice) | −80.4, −84.2 / −83.9, −86.4 | 20 | all | 0 | 6 and 4 % | 27 ms | 0 |
  | 10 MHz | −87.6 / −89.2 | 66 | all | 0 | 12 % | 60 ms | 0 |
  | 10 MHz | −87.1 / −89.2 | 20 | all | 1 | 12 % | 224 ms | 1 |
  | 10 MHz | −88.1 / −89.6 | 15 | all | 0 | 12 % | 42 ms | 0 |
  | 10 MHz | −89.3 / −90.9 | 21 | all | 3 | 13 % | 261 ms | 1 |
  | 10 MHz, −8 | −87.6 / −89.2 | 10 | all | 0 | 15 % | 57 ms | 0 |
  | 10 MHz, −16 | −91.4 / −92.8 | 10 | 94 % | 17 | 39 % | 607 ms | 7 |
  | 10 MHz, −16 | −87.4 / −89.2 | 10 | all | 0 | 13 % | 42 ms | 0 |
  | 10 MHz, −24 (twice) | −87.1, −89.2 / −89.0, −90.9 | 20 | all | 0 | 9 and 13 % | 43 ms | 0 |
  | 10 MHz, −32 | −90.6 / −93.2 | 10 | all | 0 | 20 % | 66 ms | 0 |
  | 10 MHz, before the steps | −86.8 / −88.2 | 14 | all | 0 | 10 % | 60 ms | 0 |
  | 10 MHz, after them | −82.7 / −85.6 | 15 | all | 0 | 13 % | 44 ms | 0 |

  At like power, the turns taken alternately (the three at 20 MHz and the four at 10 without a power step): a gap over 100 ms in 66 of 167 s at 20 MHz and 2 of 122 s at 10; the video broken in 2 of 3 turns and 0 of 4.
- **Further out,** 10 MHz only: the link up in 59 of 106 s at the ground, about 10 % of the video, RC 98 % lost, at −93 dBm over the frames heard. The order for 20 MHz did not get through, so there is no comparison there.
- **Raw logs:** `bench/logs/2026-12-31-10mhz-tracking/` (`1-trial-*`, `2-vend-*`; `walk/`: `w1`–`w4`, `s1`, `camlog2/`), with `pair.sh`, `wbn-walk`, `gnd.py`, `ab.sh`, `steps.sh`, `camsteps.sh`, `rcturns.py`. `walk/void/` is a round in which the camera had not taken the order.
- **Counterpart:**
  - **The control is missing.** The trial differs from the range mode in width, in the rate of video and of receipts (MCS0 for MCS1), in bitrate, in frame rate and in the ground's crystal, which followed the camera at 10 MHz only (from 0x27 to 0x33 to 0x36), all at once. 20 MHz at MCS0 with 1500 kbit/s was not run. One way it gained 2.4 dB of the 5.4 that 10 MHz at MCS0 did (2026-12-30).
  - In the broken 20 MHz turns the camera missed 54 to 96 % of the ground's receipts, while in the two longer ones the ground still got 83 and 88 % of the video: the range mode gave out on its return path too.
  - One place, one pair, turns of 10 to 97 s, and the path moved by about 8 dB. By the RSSI 20 MHz broke up from about −88 dBm, and 10 MHz once, at −91.4; it was whole at −90.6. That is 3 to 4 dB, on about 30 s at 10 MHz's edge. The reading is comparable between the widths to about 1 dB (near field, `walk/r1` and `r2`, both ends).
  - RC loses more at 10 MHz: 9 to 20 % with the video whole against 4 to 12 (5 and 12 at a like signal), and not only at the edge: 13 % at −82.7 dBm. The gaps of 224 and 261 ms are short fades on the way to the camera; 1 and 3 FEC blocks failed in those turns. The range mode's longest with its video whole were 100 and 95 ms. RC is proven under 100 ms at neither width here, and at 30 fps, the camera's lowest, not tested.
  - 10 MHz carries 1500 kbit/s against 4000 and filled 57 % of the air against 38. The up to 4 s until video ran again were mostly the camera's own restart; a change of width inside a running link was not measured.
  - The ground's devourer is not the vendored one.
- **Verdict:** at this place the trial held on 3 to 4 dB longer than the range mode, for video and for RC's share lost. How much of that is the width, and how much the rate or the crystal, is not known until 20 MHz at MCS0 is run beside it with the same crystal. (Reviewed 2026-12-31; the counts are the reviewer's and mine.)

### 2026-12-31 The RTL8812AU at 10 MHz, desk

- **Why:** the driver allows 10 MHz on this chip and this link had never run on it there.
- **Setup:** `--experimental-10mhz` and the range mode, RTL8812AU `8-1` and RTL8812BU `2-1`, −127 qdB, 60 s a run: 240 video datagrams of 781 B a second, control 37 a second each way. Trial build with devourer `e54ce95`; the three channels with `b2b05e6` (that and the RTL8812AU's crystal tracking, `34ac62a`, not merged).
- **Results,** the RTL8812AU as the ground unless noted:

  | Channel | Width | Video lost, of 14 400 | Longest receipt gap at the camera | Airings a frame, camera / ground |
  |---|---|---|---|---|
  | 64 | 10 MHz | 0 | 67 ms | 1.02 / 1.29 |
  | 64 | 20 MHz | 0 | 52 ms | 1.00 / 1.01 |
  | 149 | 10 MHz | 0 | 39 ms | 1.01 / 1.18 |
  | 149 | 20 MHz | 0 | 53 ms | 1.00 / 1.01 |
  | 100 | 10 MHz | 0 | 37 ms | 1.02 / 1.27 |
  | 100 | 20 MHz | 0 | 50 ms | 1.00 / 1.01 |
  | 100, first round | 10 MHz | 10 | 351 ms | 1.18 / 1.53 |
  | 100, first round | 20 MHz | 1 | 50 ms | 1.05 / 1.05 |
  | 100, second round | 10 MHz | 0 | 66 ms | 1.01 / 1.36 |
  | 100, second round | 20 MHz | 0 | 26 ms | 1.00 / 1.00 |
  | 100, vendored devourer, no tracking | 10 MHz | 0 | 64 ms | 1.01 / 1.30 |
  | 100, the RTL8812AU as the camera | 10 MHz | 0 | 99 ms | 1.10 / 1.21 |
- **Control lost,** of 2220 each way: in the first round at 10 MHz 75 from the ground and 9 from the camera, at 20 MHz 0 and 3; with the RTL8812AU as the camera 5 from the ground. None in the other nine runs.
- **The crystal** came to its end stop on channels 100 and 149 (code 0x00) with a tail of −9 and −7 left, so this pair is at the edge of what tracking can take out.
- **The ground's extra airings** are not the ACK timeout: alone on channel 64, 100-byte frames, 1.06, 1.07 and 1.05 airings a frame at 64, 96 and 128 µs (1125 frames each), 1.00 at 20 MHz and 1.00 for the RTL8812BU at 10. They grow beside video, so the frames probably meet it on the air. The RTL8812CU had 1.02 in the same place this morning.
- **Raw logs:** `bench/logs/2026-12-31-10mhz-tracking/` (`3-` to `8-`, `ch*`; `pair2.sh`, `reduce2.py`) and `bench/logs/2026-12-31-8812au-crystal/` (`au-*`, `bu-*`; `ack.sh`).
- **Counterpart:** near field, one card, one run a case. The first round's losses came in stretches at both widths and did not come back in six more runs; their cause is not known. No weak signal.
- **Verdict:** the RTL8812AU carries the trial at 10 MHz near field, on either end. RC beside video: the next entry.

### 2026-12-31 RC beside video at MCS0, 10 against 20 MHz (near field, the rehearsal of a second walk)

- **Setup:** the CV610 with `--experimental-10mhz`, `--experimental-mcs0` (9b43d6b) and the range mode in turns of 24 s, venc at 720p, 30 fps in the two trials and 50 in the range mode. Grounds RTL8812CU `5-1` (USB 2) and RTL8812AU `8-1` at −127 qdB, the camera's power automatic. RC-like frames of 26 bytes, 100 a second. Channel 100. The grounds are trial builds with devourer `1fdf56e` (#696, #697 and the RTL8812AU's tracking `8e92e27`, not merged). The crystal followed the camera at 20 MHz too, but slowly: the RTL8812CU's went from 0x27 to 0x2e in a turn, the RTL8812AU's started at the code of its last 10 MHz turn.

  | | RC lost, 8812CU / 8812AU | RC's longest gap | Channel busy |
  |---|---|---|---|
  | range mode, 20 MHz, MCS1, 4000 kbit/s | 0.4 / 0.7 % | 27 / 21 ms | 38 % |
  | 10 MHz, MCS0, 1500 kbit/s | 5.4 / 9.7 % | 48 / 33 ms | 57 % |
  | 20 MHz, MCS0, 1500 kbit/s | 0.1 / 0.1 % | 19 / 18 ms | 28 % |
  | the same, camera at −100 qdB | 0.9 / 0.6 % | 25 / 19 ms | 28 % |
- **The whole plan once,** 14:21 to 14:40, RTL8812CU, the same power; 28 s of each 45 s turn and 13 s of each 30 s turn counted, 8 turns an arm (4 for the range mode). No video lost in any turn.

  | | Seconds | RC lost (per turn) | RC's longest gap | Seconds with a gap over 100 ms |
  |---|---|---|---|---|
  | range mode | 112 | 0.5 % (0.4 to 0.6) | 70 ms | 0 |
  | 10 MHz | 164 | 10.4 % (6.7 to 13.8) | 58 ms | 0 |
  | 20 MHz, MCS0 | 164 | 0.4 % (0.2 to 0.8) | 125 ms | 1 |

  The one gap over 100 ms was at 20 MHz, MCS0, with the video whole; its cause is not known. This PC was compiling and running simulations during part of the run.
- **Raw logs:** `bench/logs/2026-12-31-10mhz-tracking/walk/w2/` (`r1-*`, `r2au-*`, `full-*`, `r1-cam/`, `r2au-cam/`, `full-cam/`), with `walk.py`, `gnd.py`, `cam.py` and the camera's `wbn-walk`.
- **Counterpart:** near field; the table by card rests on 7 s a turn and one run a card. It says nothing about range. No video was lost in any turn.
- **Verdict:** at the same rate and bitrate the 20 MHz channel loses almost no RC and takes half the air, but its one gap of 125 ms is over the failsafe of about 100 and 10 MHz had none. What it gives away in range is the second walk's question.

### 2026-12-31 The second walk: 10 against 20 MHz at MCS0, and the range mode, on a weak signal

- **Setup:** the CV610 (9b43d6b) on its battery, lying still at the place of the first walk, channel 100; the ground RTL8812CU `5-1` (USB 2), driver and arms as in the entry before. Video at the ground about −88 dBm, RC at the camera about −90, both ends at full power. Two runs, 15:31 to 15:44 and 15:49 to 16:00: turns of 45, 36 and 30 s, the arms in turn, the middle of each counted. In the lowered turns both ends were given the same number; by ARCHITECTURE §8, 8 qdB are about 1.8 dB on the camera and 2.6 on the ground.
- **Video,** received at the ground of what the camera sent, before the FEC:

  | Power | Range mode | 10 MHz | 20 MHz, MCS0 |
  |---|---|---|---|
  | full | 17 % (6 to 36), 4 turns, 108 s | 88 % (71 to 96), 7 turns, 162 s | 85 % (75 to 95), 7 turns, 162 s |
  | −8 qdB | | 56 % (54 to 58), 4 turns, 66 s | 31 % (21 to 39), 4 turns, 66 s |
  | −16 qdB | | 33 % (19 to 39), 4 turns, 66 s | 2 % (0 to 7), 4 turns, 66 s |
  | −24 qdB | | 10 %, 1 turn, 12 s | 0 %, 1 turn, 12 s |
  | −32 qdB | | 1 %, 1 turn, 12 s | 0 %, 1 turn, 12 s |

  Whole it was in no arm: at full power the FEC failed on 5.6 blocks a second at 10 MHz and 7.0 at 20 MHz, MCS0. A frame took about 1.7 airings at 10 MHz and 2.8 at 20 MHz, so an airing arrives more often at 10 MHz, but it lasts twice as long.
- **RC,** at the camera, full power (100 frames a second sent, once each):

  | | Range mode | 10 MHz | 20 MHz, MCS0 |
  |---|---|---|---|
  | delivered a second (per turn) | 15 (11 to 21) | 18 (6 to 40) | 28 (8 to 49) |
  | a second's longest gap, median | 287 ms | 549 ms | 189 ms |
  | longest gap | 599 ms | 2377 ms | 707 ms |
  | seconds with the link up and no gap over 100 ms | 0 of 108 | 6 of 162 | 19 of 162 |

  Turned down, about 7 a second or fewer in both trials, and no second without such a gap.
- **Why RC fails: most likely for want of air, not of signal.** The camera's repeats of its video fill the channel.
  - The ground's ACKs came through: of the video it received, 0.4 % (10 MHz) and 0.9 % (20 MHz, MCS0) came a second time, which is what a lost ACK causes. An ACK is shorter than an RC frame and sent at 6 Mbit/s; by the bits alone a loss like that would cost RC a few percent, not 72 to 82.
  - Receipts, also sent once, were lost like RC: 18 and 27 % heard.
  - RC follows the camera's airings a frame, turn by turn: at 20 MHz from 49 a second at 2.3 airings to 8 at 3.2, at 10 MHz from 40 at 1.5 to 6 at 1.9 (correlation 0.97 and 0.87 over seven turns each).
  - At the same place around 16:01, 10 MHz at 1.3 airings brought 64 RC frames a second over 39 s; 24 of those seconds still had a gap over 100 ms.
  - Not shown: whether the ground sends RC into the camera's frames or its chip drops it unsent. RC with the camera's video off, the test that would settle it, was not run.
- **Raw logs:** `bench/logs/2026-12-31-10mhz-tracking/walk/w2/` (`w1-*`, `w3-*`, `w4-wait-*`, the camera's in `w1-cam/`), counted by `count.py` and `air.py`.
- **Counterpart:**
  - One place, one evening, one card at the ground.
  - 10 MHz's lead in video is none at full power and about one power step where a third of it arrives, roughly 2 dB; at −16 qdB the 20 MHz trial had lost its return path too.
  - The 10 MHz turns were still settling (85 % in the first half of the counted seconds, 92 % in the second; 20 MHz 85 and 86), so a link that does not restart every 45 s may do better than the table.
  - Equal video at full power belongs to 1500 kbit/s: with more bitrate there is less room for repeats.
  - The range mode is not a clean comparison: more bitrate, the ground's crystal not tracked, 45 % of its video sent blind.
- **Verdict:** at 1500 kbit/s and full power 20 MHz at MCS0 carries as much video as 10 MHz; turned down, 10 MHz lasts about one step longer. RC failed in all three before the video did, most likely because the repeats left it no air, least at 10 MHz. The walk does not say which width flies further. A slow mode at this bitrate and retry limit has no dependable RC at the video's edge.

### 2026-12-31 LDPC on the camera's video: the CV610's RTL8733BU sending, near field

- **Why:** mabur, another FPV link, sends LDPC; this link sends BCC. The 8733BU was taken to have no LDPC at all, but devourer says it can send it. Only video would use it, camera to ground. The gain, about 3 dB on other Realtek chips by devourer's notes, is not known on this one.
- **Setup:** CV610 .142 sending, channel 36, −127 qdB at both ends, heard at −48 to −52 dBm; grounds RTL8812CU 5-1 (USB 2), RTL8812BU 2-1 and, for the lengths, RTL8812AU 8-1. `now_bench --ldpc alt` codes every other frame LDPC, so both codings meet the same channel; receipts stay BCC. Shares are first airings (no Retry bit), from `tools/ldpc_ab.py`.
- **It works, and near by there is nothing to gain:** to the 8812CU at MCS1, 4 and 7 nothing was lost, and 1, 9 and 4 frames of 1631 to 2165 were sent again (BCC and LDPC: 1 and 0, 4 and 5, 1 and 3). To the 8812BU, at the same rates, 98.9 % or more of the first airings arrived, the difference inside the noise. The ground's chip marks every LDPC frame as LDPC and no BCC frame.
- **An RTL8733BU hears none of it:** RTL8812CU to the camera, LDPC 0 of about 800 at MCS2 and 0 of about 800 at MCS4, at −42 and −43 dBm; BCC between them 99.5 and 97.9 %. So a ground on that chip would get no video.
- **Short frames of certain lengths do not arrive in LDPC.** `now_bench --len 14-330`, every length in turn, each sent once, to the 8812CU:

  | Rate | Payload lengths lost in LDPC | Tries of each | The same in BCC |
  |---|---|---|---|
  | MCS0, MCS1, MCS3 | 81, 94, 108 | 36, 60, 45 | all arrive |
  | MCS2 | 135, 148, 162, 175, 189; 16 (2 arrived) | about 42 | all arrive |
  | MCS4 | 135, 148, 162, 189; 16 (1 arrived) | about 46 | all arrive |
  | MCS5 | 121, 135, 162 | about 75 | all arrive |

  Longer ones, up to each rate's largest video datagram (960 bytes at MCS1 to 3790 at MCS5; mostly 8 to 39 tries): none. MCS0 was not swept over 330. All but the 16 lie where 802.11n codes a frame as two short blocks; its formulas alone do not say why these. Every other length under 331 arrived 90 % or better.
  The RTL8812AU, a chip two generations older, loses the same ones at MCS1, 2 and 5, and at MCS5 also 14 and 53. So the sender is the likely cause, mostly; no other sender was tried.
- **`now_link --ldpc`** (then a trial, camera only, off by default): video from 300 bytes of MPDU up goes LDPC, blind too; shorter video and all else stays BCC. With venc's video, 17 s a run, auto rungs, USB packing on, FEC on:

  | Run | Video sent | Lost, LDPC | Lost, BCC |
  |---|---|---|---|
  | 1, all video LDPC, BCC first | 14 037 / 14 054 | 9 | 1 |
  | 2, all video LDPC, LDPC first | 14 045 / 14 144 | 18 | 0 |
  | 3, short video in BCC | 14 048 / 14 086 | 2 | 2 |

  Lost counts only frames sent to the peer's address; 533 to 717 a run (4 to 5 %) went blind at the start and are in neither column. Run 3 had LDPC first. In runs 1 and 2 the lost frames had used all 8 airings while fewer frames than in BCC were resent, and run 1's LDPC half ended at rung 3, not 5.
- **What does not help here:** pinning the 8812BU's receiver gain (`rx.igi`) is no weak signal. All arrives at 0x47 and nothing at 0x4a, both codings alike.
- **Raw logs:** `bench/logs/2026-12-31-ldpc/` (`cu-*`, `bu-*`, `rev-*`, `len-*`, `e2e*`, `dry1-*`).
- **Counterpart:**
  - **No gain is shown here**, near field, where BCC loses next to nothing either; the walk below shows one. `now_bench --mcs 0,1,2,3,4 --ldpc alt` with `tools/ldpc_walk.py` is ready for a walk (`dry1-*` is its rehearsal on the desk, at MCS0, 1, 3, 5 and 7 to both grounds: 98 % or better everywhere).
  - How far to trust the walk's reducer (`ldpc_walk.py`), from made-up walks, 60 for each plan and true gain, with stalls, fading and 0.5 dB of noise in the RSSI:

    | Plan | No gain: claimed one | 1, 2 or 3 dB: "better" | one rate only, "not shown" | nothing found |
    |---|---|---|---|---|
    | a still minute at −79 to −89 dBm, then a walk with stops | 0 of 60 | 154 of 180 | 26 | 0 |
    | five still turns, 2 dB apart, from −75 to −85 dBm down | 0 of 60 | 180 of 180 | 0 | 0 |
    | the same from −87 to −90 dBm down | 0 of 60 | 180 of 180 | 0 | 0 |
    | a still minute at −80.5 dBm, then only strong signal | 0 of 60 | 66 of 180 | 109 | 5 |

    So a place that is too good hides a gain. The dB figures are rough and often withheld: for a true 3 dB, 9 of 10 were between 2.6 and 4.5 with stops, 1.7 and 3.3 for the five turns (2.1 and 3.2 from the weaker place), 0.5 and 3.5 at the place that is too good. Made-up means a smooth loss curve and fading as assumed; the real path may do worse: with the codings swapped at random in the real walk's logs, by 5 s, the reviewer got a false claim in 2 of 80.
  - Run 3 is one pair of 17 s; 2 against 2 does not prove the two equal.
  - The lengths over 330 were swept only to the 8812CU; the 8812AU lost two at MCS5 that the 8812CU heard, so the ground has a part in it too.
  - One camera, one unit of each ground. The MT7612U and MT7921 were not tried as grounds, the RTL8812AU only for the short lengths.
- **Verdict:** possible; whether it gains, the next entry says.

### 2026-12-31 LDPC on a weak signal: the walk

- **Setup:** the same camera on battery, lying still, channel 100, `now_bench --pps 400 --len 1000 --mcs 0,1,2,3,4 --ldpc alt` (about 210 frames/s left it), each frame aired once and blind; two muted grounds in the house, RTL8812CU 5-1 (USB 2) and RTL8812BU 2-1. 14 turns of about 27 s at two places: nine at the far one (0 to −32 qdB, 15:44 to 16:04), five about halfway (−36 to −68 qdB). Reduced by card with `tools/ldpc_walk.py`; the shares of ten of the 28 logs recounted from the per-second lines, the same within 1 of 100. The camera's own logs (`w1-cam/x8-*.gz`): 5478 to 5799 frames sent a turn, none failed, as many as the grounds' counters say.
- **LDPC is better, at every rate and on both grounds.** Frames of 100 more than BCC, where the rate was at its limit (99 % range), and the rough lead in dB:

  | Rate | 8812CU | dB | 8812BU | dB |
  |---|---|---|---|---|
  | MCS0 | +10.4 (7.6 to 12.5) | 1.8 | +42.7 (35.4 to 49.5) | 1.6 |
  | MCS1 | +25.6 (22.2 to 29.4) | 2.9 | +35.4 (26.2 to 43.5) | 1.3 |
  | MCS2 | +17.7 (14.8 to 21.0) | 1.6 | +49.8 (38.8 to 58.6) | 1.0 |
  | MCS3 | +15.8 (14.1 to 18.3) | 1.3 | +46.3 (43.0 to 50.0) | 2.5 |
  | MCS4 | +23.1 (18.4 to 27.6) | 1.5 | +24.8 (21.5 to 28.7) | 0.9 |

- **It repeats:** at the far place, 0 qdB, three turns, BCC / LDPC: 8812CU MCS1 3.8 / 37.7, 16.7 / 63.4 and 5.4 / 45.9 %. The chip marked every LDPC frame heard and no BCC frame.
- **Real video, near field, before the merge:** venc at 4 Mbit/s, −127 qdB, channel 36, runs of 58 s, LDPC and BCC in turn (8812CU: LDPC, BCC, BCC, LDPC; 8812BU: BCC, LDPC). Lost after 8 airings: LDPC 10, 21, 7 (38 of 143 927 video frames), BCC 8, 9, 21 (38 of 143 850); not counted there are the frames sent blind, 1183 and 1213. No difference shown, by three runs a side that differ among themselves from 7 to 21. Against LDPC: more frames were sent again (1513 to 1371), and one of its runs ended at rung 4 after 28 s at the top one, the others at 5 after 37 to 42 s. FEC blocks failed: 0 and 6, all six in the ground's first second, so no point for LDPC. Two BCC runs of 17 s before them, one to each ground, lost none (3 blocks failed, in the first second too). A first LDPC run to the 8812BU did not start, another program held the adapter; it was repeated. Raw logs: `bench/logs/2026-12-31-ldpc-merge/`.
- **Raw logs:** `bench/logs/2026-12-31-10mhz-tracking/walk/w2/`: `w1-21` to `w1-25`, `w4-01` to `w4-04`, `w6-01` to `w6-05`, each `_x_*-5-1.ndjson` and `_x_*-2-1.ndjson`.
- **Counterpart:**
  - It is a dB or two, not the 3 dB of devourer's notes, and the dB are rough: eight of ten lie between 0.9 and 1.8, and the two higher ones (2.9, 2.5) are not to be quoted alone. Where the signal is good it gains nothing, and where a rate is dead it stays dead: MCS2 and up at the far place on the 8812CU, 0.0 % in both.
  - On the 8812CU the losses grow slowly as the signal falls, also at low rates (MCS0 91.5 / 93.9 % at −80 dBm, where the 8812BU beside it lost nearly nothing), spread over all seconds. That is not plain noise; the cause is unknown, and it makes that card's dB figures less sure.
  - At the far place the 8812BU heard about 4 dB more in the last four turns than in the first five, the 8812CU did not. The operator may have walked past; not proven. BCC and LDPC alternate within a turn, so the comparison stands.
  - The 99 % ranges are of the seconds within these turns, not of turns to come. On the 8812BU MCS2 rests on one turn, MCS1 on two and MCS0 on three, and MCS3's +46.3 mixes turns of +66 to +74 with turns of +12. Redrawn by whole turns the ranges are far wider (8812BU MCS3 +12 to +72, 8812CU MCS1 +12 to +39); nine of the ten stay above 0, and MCS2 on the 8812BU, one turn, cannot be redrawn so.
  - **It lengthens video only.** RC, receipts and control go to the camera, whose RTL8733BU hears no LDPC. At the far place RC had already failed: of 100 frames a second 15 to 28 arrived in every mode tried (the 10 MHz trial's record of the same walk, PR #136; not recounted here). Where RC gives out first, LDPC adds no range that can be flown.
  - One camera, two places, one afternoon, about 15 % of the channel taken by others. Frames of 1000 bytes aired once: with 8 airings and FEC the picture gains less than these shares. The gain was not seen on real video.
- **Verdict:** worth having for the picture near the edge, a small gain at no cost in airtime for grounds that can hear it; it does not make the link usable further out while RC gives out first. An 8733BU ground would get no video, so since the same day that chip is for the camera only (D10, the operator) and `now_link` refuses it as a ground. And the camera's video is LDPC by default on every camera adapter (D53, the operator, the same day): the next entry.

### 2026-12-31 LDPC by default: the other camera chips as senders, and the default on the camera

- **Setup:** near field, −127 qdB, channel 36. Senders RTL8812CU 5-1 (USB 2), RTL8812BU 2-1 and RTL8812AU 8-1, `now_bench --ldpc alt --len`, each frame aired once and blind, STBC where the chip has two chains; the others muted as grounds. Heard at −34 to −47 dBm.
- **All three send LDPC, and no length of 264 bytes of payload or more is lost in it** (264 is the shortest that goes LDPC). What arrived, BCC / LDPC:

  | Sender → ground | MCS1 | MCS2 | MCS3 | MCS5 | MCS4, to 2300 bytes |
  |---|---|---|---|---|---|
  | 8812CU → 8812BU | 2667 / 2674 | 3570 / 3567 | 4530 / 4522 | 4943 / 4933 | 6168 / 6155 |
  | 8812BU → 8812CU | 2995 / 3006 | 4169 / 4171 | 5092 / 5087 | 5416 / 5439 | 6703 / 6698 |
  | 8812AU → 8812CU | 2846 / 2844 | 3949 / 3926 | 4745 / 4762 | 5200 / 5219 | 6281 / 6275 |

  Lengths 264 to 1500 at MCS1, 2, 3 and 5, two to four tries of each in each coding. At MCS4 the 8812AU also heard the 8812CU (5701 / 5789) and the 8812BU the 8812AU (7349 / 7352).
- **The default on the CV610** (RTL8733BU, venc's video, no flag): `up` says `"ldpc":true`. Lost after 8 airings, runs of 19 s: 2 of 16 044 and 0 of 16 081 to the 8812CU, 1 of 16 063 to the 8812BU. With `--no-ldpc`: 2 of 7644 (9 s) and 1 of 16 187, to the 8812CU.
- **Raw logs:** `bench/logs/2026-12-31-ldpc-senders/`, `bench/logs/2026-12-31-ldpc-merge/` (`def-*`, `no-*`).
- **Counterpart:**
  - The 8812CU as the ground did not mark up to 1 % of these LDPC frames as LDPC; it had marked all of the 8733BU's. They arrived all the same.
  - Near field only: it shows that these senders' LDPC is received, not that they gain by it. The gain was measured with the RTL8733BU alone.
  - One length each way was missed at MCS4 by the 8812AU as the ground, with three tries (2167 in LDPC, 2175 in BCC): chance, by the look of it.
  - The first LDPC run to the 8812CU climbed to rung 3 only in its 19 s. So did the BCC runs around it at first (rung 1 after 9 s, rung 5 after 18), and the next LDPC run was at rung 5 after 13 s: the channel, not the coding, as far as these few runs tell.
  - **The RTL8812EU was not tried:** none is at hand. It counts as supported by the operator's word, to be confirmed with a card. As grounds the MT7922, MT7921, RTL8822CE and MT7612U were not tried with LDPC either.
- **Verdict:** the default stands for the four chips tried as senders; the RTL8812EU is to be confirmed.

### 2026-12-31 LDPC: the RTL8812EU as a camera, the MT7612U as a ground

- **Setup:** near field, −127 qdB, this PC, both adapters in turn at 7-1 on USB 2, build of `f85eaae` (main `8df26f8`). Lengths: `now_bench --ldpc alt --len`, blind, each frame aired once, the ground muted, channel 36, 264 to 1500 bytes of payload (to 2300 at MCS4). What arrived, BCC / LDPC:

  | Sender → ground | MCS1 | MCS2 | MCS3 | MCS4 | MCS5 | Heard at |
  |---|---|---|---|---|---|---|
  | 8812EU → 8812BU | 2846 / 2843 | 3950 / 3954 | 4572 / 4538 | 6611 / 6587 | 4621 / 4603 | −43 dBm |
  | 8812BU → MT7612U | 3362 / 3356 | 4623 / 4625 | 5428 / 5450 | 6806 / 6809 | 6040 / 6046 | −52 dBm |

  Of the frames aired, 99.0, 99.5, 93.8, 95.9 and 87.4 % arrived from the 8812EU (MCS1 to 5) and 88.4 to 93.8 % at the MT7612U, the two codings within 0.7 points. No length was lost in either coding, and both grounds marked every LDPC frame as LDPC.
- **`now_link` at both ends, no coding flag, auto,** 500 made-up datagrams of 1000 bytes a second. The camera's `up` says `"ldpc":true`, `"stbc":true` in both:
  - 8812EU → 8812BU, 14 s: 1 of 7006 lost after 8 airings, 110 sent again. With `--no-ldpc`: 0 of 7006, 114 sent again.
  - 8812BU → MT7612U, 18 s: 3 of 9001 lost, 177 sent again. No BCC run beside it.
- **The bench camera's own video** (RTL8733BU, blind at MCS1, channel 60, nothing changed on it) heard by the muted MT7612U, 25 s at −66 dBm: 20 640 video packets, 19 242 of them LDPC (the rest are the short ones), 12 repaired by FEC, no block failed.
- **From the fpvNOW session, not recounted here:** the MT7922 and the Deck's RTL8822CE hear the same camera's LDPC video, near field, muted: 0 of 2138 and 2 of 1818 frames with a loss.
- **Raw logs:** `bench/logs/2026-12-31-ldpc-senders/` (`eu-*`, `mt-*`).
- **Counterpart:**
  - Near field only: LDPC is sent and received, no gain is shown and no range.
  - The 8812EU sat on a PC and sent made-up data: no camera board and no real video.
  - The `now_link` runs were short and slow to climb: the 8812EU stayed at rungs 1 and 2 (in BCC at 1), the MT7612U run reached 3. MCS4 and 5 are covered by the length runs alone.
  - The MT7921 has not been tried with LDPC.
- **Verdict:** the RTL8812EU is confirmed as an LDPC sender and the MT7612U as a ground for it, near field. The default (D53) stands.

### 2026-12-31 LDPC: the MT7921 (PCIe) as a ground

- **Setup:** the MT7921 of a Radxa X2L, `--adapter pci:` through `mt7921_run.sh`, headless; the sender an RTL8812BU on the bench PC (STBC). −127 qdB, heard at −61 to −67 dBm, build of `f85eaae` (main `8df26f8`).
- **Lengths** (`now_bench --ldpc alt --len`, blind, aired once, the ground muted, channel 36, 264 to 1500 bytes, to 2300 at MCS4). What arrived, BCC / LDPC: MCS1 3407 / 3398, MCS2 4657 / 4663, MCS3 4629 / 4604, MCS4 7199 / 7200, MCS5 6433 / 6414: 93.5 to 97.2 % of the frames aired, the two codings within 0.7 points. No length was lost in either, and every LDPC frame was marked as LDPC.
- **The bench camera's own video** (RTL8733BU, blind at MCS1, channel 60), the MT7921 muted, 24 s at −63 dBm: 19 459 video packets, 18 108 of them LDPC, 1 repaired by FEC, no block failed.
- **`now_link` at both ends, auto, channel 100,** 500 made-up datagrams of 1000 bytes a second, 23 to 24 s a run, in the order on, off, off, on, on, off:

  | Coding | Lost after 8 airings | Sent again, by run | At rung 5 after |
  |---|---|---|---|
  | LDPC (the default) | 0 of 35 518 | 30, 0, 0 | 12, 11, 12 s |
  | `--no-ldpc` | 0 of 36 009 | 0, 3, 0 | 12, 12, 12 s |

- **Raw logs:** `bench/logs/2026-12-31-ldpc-senders/` (`a-*` channel 36 and the camera, `c100-*` channel 100).
- **Counterpart:**
  - **The same runs on channel 36, before those, went against LDPC.** Three runs a side, in this order:

    | Run | Lost | Sent again | Receipts lost | Rungs |
    |---|---|---|---|---|
    | LDPC | 2 of 9505 | 241 | 48 | 1, 2 |
    | BCC | 2 of 10 003 | 108 | 24 | 1 to 4 |
    | LDPC | 7 of 13 503 | 183 | 41 | 1 to 5 |
    | BCC | 6 of 14 009 | 168 | 36 | 1 to 5 |
    | BCC | 1 of 14 000 | 192 | 35 | 1 to 4 |
    | LDPC | 10 of 14 002 | 565 | 113 | 1, 2 |
    | LDPC together | 19 of 37 010 | 989 | 202 | |
    | BCC together | 9 of 38 012 | 468 | 95 | |

    A seventh, in LDPC, was stopped after 7 s at rung 1: 0 of 3506 lost, 86 sent again, 12 receipts lost. It is not in the sums.
  - **The channel is the likely cause, not a proven one.** The receipts are BCC and go the other way, and in the LDPC runs they too were lost about twice as often. The MT7921 gives no busy reading. On channel 36, 15 to 25 minutes before (the entry above), the RTL8812BU and MT7612U as grounds read about 36 to 46 % with the link's own video at rung 1, and 70 to 91 % in bursts of 1 to 3 s; on channel 100 the MT7612U reads 30 to 39 % at rung 1 and has no bursts. So others took very roughly 35 to 60 % of the air in those bursts. Idle, channel 36 read 1 to 5 % in most seconds (60, 72 and 51 in three), and channels 100 to 161 read 0 % for 4 s each (on screen, not logged). That LDPC suffers more under other traffic is not ruled out.
  - The 30 frames sent again in the first run on channel 100 go with 30 lost receipts; the two later LDPC runs had none sent again.
  - The MT7612U, slow to climb on channel 36 in the entry above, was repeated on channel 100, one run each: LDPC lost 1 of 11 510 with 22 sent again (2 receipts lost, so not explained by those), BCC 0 of 12 002 with 3, at rung 5 after 12 and 11 s (`c100-mt-*`). The RTL8812EU was not repeated, and why it was slow is open.
  - On channel 100 what little was sent again was mostly in LDPC: 30 to 3 over the MT7921's runs, all 30 in one of three, and 22 to 3 with the MT7612U.
  - Near field, one sender, no range and no gain. The MT7922's and RTL8822CE's figures are the fpvNOW session's.
- **Verdict:** the MT7921 hears LDPC, and on a quiet channel the default lost no frame and climbed no slower. Of the supported grounds only the RTL8812EU has not been tried as a receiver of LDPC (it has sent it: above).

### 2026-12-31 The 10 MHz mode: changed live between the CV610 and a ground, and the scan at both widths (near field)

- **Setup:** the CV610 (RTL8733BU) with this branch from its `/tmp`, −127 qdB at both ends, channel 100, venc's own video; grounds RTL8812CU `5-1` (USB 2) and RTL8812BU `2-1`; both ends with devourer `1ca2330`, newer than the vendored one. Run `a1` and `b1` before the review's fixes, `c1` to `c3` with them and with LDPC (D53).
- **The change:** 8 of 8 with both ends running were kept (4 each way, in `a1`, `b1` and `c1`), each about 2 s after the retune. The ground's retune took about 40 ms; the camera's about 0.3 s to 10 MHz and 1.4 s back to 20 (321, 278 and 1428 ms in the log). So the picture stops for about half a second to 10 MHz and 1.4 s back, and once more for about 1.4 s when venc changes its frame rate.
- **The way back:** the ground killed as it retuned: the camera went to 10 MHz alone, was back at 20 on its own, and a ground started again at 20 had it within 10 s. Nothing had been saved.
- **At 10 MHz** the ground missed no video datagram in 45 s (13 913 received, seconds with a change left out), channel 54 to 56 % busy. With LDPC the camera's count over 14 s: 2 of 3907 lost, 1.006 airings a frame, 27 of 574 receipts missed, the longest gap 486 ms.
- **The scan** (RTL8812BU): 7.6 s for 50 dwells; the camera found on channel 100 at 10 MHz with 6 receipts, and after the change back at 20 with 4. At 10 MHz it was also heard on 104, 35 dB weaker.
- **Raw logs:** `bench/logs/2026-12-31-10mhz-mode/` (`a1-*`, `b1-*`, `c1-*` to `c3-*`, `c-cam.ndjson`), with `cam-m10.sh`, `gnd-m10.sh` and `drive.py`.
- **Counterpart:**
  - Near field, two ground cards, one camera, one channel, 7 to 26 s at 10 MHz a run. No weak signal: a change where the link flickers is only modelled in the tests.
  - The RTL8812AU, the RTL8822CE and an ear were not run in this mode. RC and the tunnel were not on.
  - Why the RTL8733BU needs 1.4 s for the way back is not known.
  - A ground from cold, whose crystal is too far off to hear the camera, was not met and so not tried.
- **Verdict:** the change, its way back and the scan work near field.

### 2026-12-31 The 10 MHz mode with the corrected rule for keeping a change, driven by fpvNOW (near field)

- **Setup:** run by the fpvNOW session, recounted here. The CV610 (RTL8733BU) and an RTL8812BU at `2-1` as the ground, both `b0a536a` (the rule of `7e277fb`) with devourer `1ca2330`, channel 60, −127 qdB at both ends, about −55 dBm.
- **The change:** 10 of 10 kept at both ends (5 to 1500, 5 back to auto or AUTO 60; `a1`, `f1` and `camera-live.txt`), 2 to 4 s after the retune. No split.
- **A camera that takes no part:** its `now_link` was stopped once the change was announced. The ground went to 10 MHz alone and back after 10 s (`b1`); the two linked again at 20 MHz when the camera's was started.
- **The camera alone at 10 MHz** by its own page's request, with no ground: a ground at 20 MHz found it with the scan (7.6 s) and linked (`c1`). Both ends started again at 10 MHz: linked there (`d1`).
- **MT7612U as the ground:** it stayed at 20 MHz with a warning, heard nothing of the camera at 10 MHz for about 19 s, and linked once the camera's own page had set it back to 20 (`e1`).
- **Video at 10 MHz,** in the 57 s with no change or scan in the 5 s before and without the first second of a link: 17 460 packets received; the FEC repaired 2 and could not repair 2 blocks, all in `a1`. Over all 104 linked seconds at 10 MHz 9 blocks failed: 6 at the five changes to it, 1 after the scan, and those 2.
- **Raw logs:** `bench/logs/2026-12-31-10mhz-mode/fpvnow/`.
- **Counterpart:** near field, one ground card, one camera, one channel, one evening. No change on a weak signal: that is only modelled (ARCHITECTURE §3), and there the two can still part. **The case the rule was corrected for, one direction dead while the other is heard, was not run on a radio.** In `b1` the ground heard nothing at all, where the old rule goes back too, and the camera's own way back was not seen. The picture stops for each retune (entry above). An ear, the RTL8812AU, the RTL8812CU with this rule and the RTL8822CE were not run.
- **Verdict:** near field, changes are kept at both ends, and a ground whose camera falls silent goes back. The corrected part of the rule is only modelled and in the unit tests.

### 2026-12-31 LDPC: the RTL8812EU as a ground

- **Setup:** the RTL8812EU at 7-1 on the bench PC (USB 2), the RTL8812BU of a Radxa X2L at the other end (STBC both ways). −127 qdB, channel 100, heard at −62 to −65 dBm (as the camera: −43), build of `f85eaae` (same code as main `ded4623`).
- **Lengths** (`now_bench --ldpc alt --len`, blind, aired once, the ground muted, 264 to 1500 bytes, to 2300 at MCS4). What arrived, BCC / LDPC: MCS1 3580 / 3581, MCS2 4956 / 4955, MCS3 6056 / 6059, MCS4 7698 / 7699, MCS5 6598 / 6598: 99.8 to 100 % of the frames aired. No length was lost in either, and every LDPC frame was marked as LDPC.
- **`now_link` at both ends, auto,** 500 made-up datagrams of 1000 bytes a second, 22 s a run, in the order on, off, off, on:

  | Coding | Lost after 8 airings, by run | Sent again, by run | At rung 5 after |
  |---|---|---|---|
  | LDPC (the default) | 0 and 1, of 22 011 together | 3 and 11 | 12, 12 s |
  | `--no-ldpc` | 1 and 3, of 22 008 together | 7 and 5 | 12, 12 s |

- **The same card as the camera again,** the Radxa's RTL8812BU as the ground, channel 100, 18 s, one run each: 0 of 9001 lost in LDPC and 0 of 9006 in BCC, 76 and 25 sent again, rung 5 after 12 s in both. On channel 36 it had stayed at rungs 1 and 2 in LDPC and at 1 in BCC, in runs of 14 s (above): the channel there, most likely, whose bursts of 70 to 80 % busy are in those runs' logs. The ground was another RTL8812BU then, so it is not proven.
- **Raw logs:** `bench/logs/2026-12-31-ldpc-senders/` (`eug-*` as the ground, `euc-*` as the camera).
- **Counterpart:**
  - Near field only, made-up data, one card: no range and no gain.
  - As the camera it had more sent again in LDPC on this quiet channel, 76 (in 14 of 18 seconds) against 25 (in 6 of 18), and lost receipts do not explain it: none were lost after the first second. One run each. Six more runs did not repeat the total, but its direction outside BCC's bursts (next entry).
  - As the camera it missed 25 and 24 receipts in its first second, in LDPC and in BCC, and none after that. The level in its first line is wrong too (−7 and −9 dBm). Cause and fix: next entry. (Corrected: this said that the level crept for 18 s. `rx.rssi` is the mean since the start; second by second it stood at −61 to −65 from the second line on.)
  - The second BCC run fell back from rung 5 to 4 after 18 s.
- **Verdict:** the RTL8812EU hears LDPC, near field. With it every supported ground has been tried as a receiver of LDPC, and every camera adapter as a sender. Not all equally: the RTL8812AU as a ground only muted, in length runs (short lengths, and the full sweep at MCS4), and the MT7922 and the RTL8822CE by the fpvNOW session, muted and at MCS1 only.

### 2026-12-31 LDPC resends, a busy channel, and stale frames at a start (issue #145, points 1, 2 and 5)

- **Setup:** the RTL8812EU at 7-1 and the RTL8812BU at 2-1, both on the bench PC, −127 qdB, near field, channel 100 where not said otherwise; code of main `f24a85b`. The RTL8812EU had been started with devourer `1733d80` before, and keeps that crystal setting until it is replugged.
- **Point 1, resends with the RTL8812EU as the camera.** `now_link` at both ends, auto, 500 made-up datagrams of 1000 bytes a second, 22 s a run, in this order:

  | Run | Lost | Sent again (in seconds) | At rung 5 after |
  |---|---|---|---|
  | LDPC | 0 of 11 000 | 43 (16) | 12 s |
  | BCC | 2 of 11 002 | 27 (6) | 17 s |
  | BCC | 7 of 11 004 | 62 (9) | 18 s |
  | LDPC | 0 of 11 006 | 35 (15) | 12 s |
  | LDPC | 0 of 11 001 | 29 (10) | 12 s |
  | BCC | 0 of 11 002 | 31 (12) | 12 s |
  | LDPC together | 0 of 33 007 | 107 | |
  | BCC together | 9 of 33 008 | 120 | |

  The 76 against 25 of the entry above is not repeated in the totals. But three seconds in two BCC runs hold 55 of its 120 (16; 10 and 29), and by rung LDPC is above BCC outside those:

  | Rung | LDPC, sent again | BCC, sent again |
  |---|---|---|
  | 1 to 3 | 10 of 13 507 | 57 of 19 008, 55 of them in the bursts |
  | 4 | 20 of 4500 (8, 7, 5 by run) | 7 of 4500 (1, 4, 2) |
  | 5 | 77 of 15 000 | 56 of 9500 |

- **The two codings in the same seconds** (`now_bench --ldpc alt`, every other frame, blind, aired once, 1000 to 1100 bytes, 14 to 16 s), what arrived of the frames aired. A quiet second is one with 97 % or more arrived, a line drawn afterwards:

  | Channel | Sender → ground | MCS | BCC | LDPC | Lost in quiet seconds, BCC / LDPC | Lost in the others |
  |---|---|---|---|---|---|---|
  | 100 | 8812EU → 8812BU | 4 | 100.0 % | 99.9 % | 3 / 9 of 7607 each | none |
  | 100 | 8812EU → 8812BU | 5 | 99.7 % | 99.5 % | 26 / 40 of 8304 | none |
  | 36, busy | 8812EU → 8812BU | 4 | 90.4 % | 92.0 % | 14 / 60 of 3850 | 820 / 640 of 4856 |
  | 36, busy | 8812BU → 8812EU | 4 | 91.2 % | 90.9 % | 38 / 50 of 4410 | 730 / 745 of 4361 |

  The last row leaves its first second out: `now_bench` counts the start of point 5 as lost there.
  **Point 2:** in the busy seconds, down to 70 to 82 %, LDPC did no worse. In the quiet ones it lost about twice as many single airings, 0.66 against 0.34 % together, a good half of the difference from one run. The length runs with the RTL8812EU as the ground (`eug-*`, above) show no such difference. The channel can explain the MT7921's runs on channel 36 (above), but that card was not in these, and its 989 against 468 stays unexplained.
- **Point 5, the RTL8812EU's first second: old frames, let through.** The chip keeps the first frames it hears during `InitWrite`, most at a level that means nothing (−97 to −108 dBm, once +127), is deaf for the rest of it, and hands them up in one batch with the first USB reads. `now_link`'s one-time drain of 2026-11-22 relied on those coming first. A debug build shows the batch 1.5 ms after the drain, which had found nothing (`rx.stale` 0).
  - **As a ground this reaches the player:** 3 to 8 video datagrams 1.42 to 1.44 s old, then a jump of 707 to 713. The harm of 2026-11-22, back.
  - **As a camera:** 24 receipts "lost" and a wrong level in the first line, and the link up on old receipts. In one of the two starts 5 more receipts a second went missing after that: not explained.
  - **Why it came back,** by reading, not timed: since the devourer of 2026-11-24 the RTL8812EU's RX loop reads a register before its first USB read where the end has an ACK address, and waits there for a lock that the driver's coex tick and `SetAckResponder` take too. So the order is open, and the first read can come later than any fixed wait. A muted ground has no ACK address: there nothing held the drain back, so it probably never worked.
- **Fix:** what an adapter hands up within 30 ms of its first frame is dropped, whenever that frame comes, up to a second after the start; for the link's adapter and for an ear. `ground_run_test` has old frames right at the start, 2 ms and 60 ms after it, and from an ear: main's code lets 8 of 8 out at 2 and at 60 ms, the final form none. A first frame after more than a second is live and stays.
- **On air, a first form of the fix** (a fixed wait of 30 ms, then the drain; the review found it too weak). One camera running, the ground started again and again, what its player got, by send time and number in each datagram:

  | Ground | Build | Starts with old video / starts | `rx.stale` |
  |---|---|---|---|
  | RTL8812EU | before | 3 / 3 | 0 |
  | RTL8812EU | before, devourer `1733d80` | 2 / 3 | 0 |
  | RTL8812EU | first form | 0 / 4 | 17 to 30 |
  | RTL8812BU | before | 1 / 1 (two datagrams, 265 and 61 ms) | 1 |
  | RTL8812BU | first form | 0 / 1 | 23 |

  The RTL8812EU as the camera, two starts each: 24 and 30 receipts lost in the first line before, 0 and 0 with it, and the level right at once (−56 dBm).
- **The final form on air: the fpvNOW session's runs of the same evening** (the RTL8812CU and 8812BU read from its list of starts; the Deck as it told). Grounds beside camera 5743's own video, muted, channel 60, about 800 packets a second; old is more than 100 ms behind the stream's RTP clock, or a jump of more than 50 packets.

  | Ground | Before | First form | Final form (`98e11d3`) | Dropped at the start |
  |---|---|---|---|---|
  | RTL8812CU | 8 / 8 starts with old video (4 with each devourer): 9 to 14 datagrams, 1.3 s old, then a jump of some 800 | 0 / 4 | 0 / 8 | 26 to 45 |
  | RTL8812BU | 1 / 6: 6 datagrams, 0.27 s old | 0 / 6 | 0 / 16 | 23 to 44 |
  | RTL8822CE (Steam Deck) | 0 / 3 | not run | 0 / 3 | 18 to 33 |

  The Deck did not show the fault, so there it is only no harm.
- **The final form, by the 10 MHz mode's session,** in turns with main's build `49e814f` (devourer `1733d80` in both); raw logs `bench/logs/2026-12-31-stale-start/` in its checkout. Starts with old video:

  | Setup | Main's build | Final form | Recounted here |
  |---|---|---|---|
  | RTL8812CU, linked and sending, channel 132, a made-up camera | 5 / 5: 4 to 10 datagrams, 1.36 s old | 0 / 5 | yes |
  | RTL8812BU, the same | 5 / 6: one datagram, 0.27 s old | 0 / 6 | yes |
  | RTL8812CU muted, on one core with three busy loops | 3 / 4: 1.5 s old | 0 / 4, at the start; about 2 s in, two runs with the fix and one with main's had 12 to 34 datagrams 100 to 148 ms late, from the starved host | in the review |
  | An ear from the start, both ways round, muted | 1 / 4 | 0 / 4 | in the review |
  | An ear added by `/ear`, both ways round, muted | 10 / 12, all from the ground's own start; in one of main's runs the ear did not open | 0 / 12 | in the review |
  | MT7922 (PCIe), muted | 0 / 5 | 0 / 5, 24 to 31 frames dropped | in the review |

  A camera started beside a running ground, two starts each, receipts lost after two seconds: RTL8812CU 83 and 83 before, 40 and 40 after (first line: 63 and 43, 0 and 0, but with the fix it had heard only 3 by then); RTL8812BU 3 and 2 before, 1 and 6 after. One RTL8812BU start with the fix went on to 10 lost after six seconds, the other three stayed at 1 to 3.
- **The final form with the RTL8812EU,** linked and sending, channel 100, devourer `1733d80` in both builds, in turns (`joinf-*`, `cf-*`): as the ground old video in 0 of 4 starts, 23 to 32 frames dropped, against 2 of 2 with main's build (8 and 1 datagrams, 1.44 s old, then a jump of 709 and 716). As the camera, two starts each: 0 and 0 receipts lost against 23 and 54, 23 and 38 frames sent blind against 3 and 4, the level right at once.
- **Automatic TX power** (D52) is not misled, by its code: a ground's start follows a silence, after which it holds the limit for 10 s. Not run.
- **Raw logs:** `bench/logs/2026-12-31-ldpc-senders/` (`r145-*`, `st-*` the debug build, `join*`, `cs-*`, `cf-*`).
- **Counterpart:**
  - The final form has not run on a camera board. Without a radio, old receipts at a camera and an ear added by `/ear` are not tested.
  - In the camera starts more frames went out blind with it: 330 and 389 against 215 and 256 (RTL8812CU), 264 and 242 against 216 and 225 (RTL8812BU), 23 and 38 against 3 and 4 (RTL8812EU). The RTL8812EU's at 500 datagrams a second. In the other two the sender had fallen behind while the camera came up and caught up in the first second (about 3040 and 1040 datagrams), so with either build many went out before the link was up. The link comes up later.
  - The 40 that remain with the RTL8812CU come with both builds, while its sender catches up: probably the busy air, not checked. Gaps of 1 to 8 datagrams just before an ear is on came with both too, 3 joins with the fix and 1 without.
  - `rx.stale` now counts up to 30 ms of live frames too, so a number there no longer means old frames.
  - A batch in two parts more than 30 ms apart, or a first read more than a second late, would still come through: not seen (the batch came within 0.2 ms).
  - 0 of 4 starts still allows a rate of about one in two (95 %); the final form has 0 of 9 on the two cards with the old frames at every start or nearly (RTL8812EU, 8812CU), linked, and 0 of 12 more with the RTL8812CU muted.
  - The cost: up to 30 ms of live frames once per start, also of a camera switched on within the ground's first second. On a camera the first two receipts go, so the link comes up about 50 ms later, by reading. With the first form it sent 17 and 18 blind frames against 2 and 9; the final form: above.
  - Point 2: one pair of cards, one run each way, MCS4, a strong signal. Not a weak one.
  - The start comparison and the channel 100 runs share one PC and one evening.
- **Verdict:** no video was lost in LDPC, and in busy seconds it did no worse than BCC. In quiet seconds it lost more single airings, and outside BCC's bursts it had more sent again: small, made good by the resends, cause open. #145 point 1 stays open for that. Point 5 was a fault of `now_link`, not of LDPC.

### 2026-12-31 devourer `1733d80` against `d1c7080`: grounds of the CV610

- **Setup:** near field, −127 qdB at both ends, channel 132, main `ded4623`. The CV610 (RTL8733BU) with `1733d80` from its `/tmp`, venc's own video in auto. The ground started anew for each run of 14 s, the two drivers in turns: the RTL8812BU at `2-1` on USB 3, five starts with each, the RTL8812CU at `7-1` on USB 2, ten with each, and the RTL8812EU there, four with each. Heard at −43 to −50 dBm (8812BU), −47 to −58 dBm (8812CU) and −56 to −57 dBm (8812EU); `rx.rssi` is the mean since the start, not of the second.
- **Every start linked,** 38 of 38. What the camera counted, and the time from the program's start to its `up` line:

  | Ground, driver | Delivered | Lost | Arrived only as a repeat | `up` after, median |
  |---|---|---|---|---|
  | 8812BU, `d1c7080` | 49 520 | 1 | 81 | 1.64 s (1.56 to 1.80) |
  | 8812BU, `1733d80` | 50 662 | 0 | 59 | 1.33 s (1.23 to 1.58) |
  | 8812CU, `d1c7080` | 65 227 | 0 | 24 | 5.74 s (5.74 to 5.97) |
  | 8812CU, `1733d80`, without the run below | 58 570 | 0 | 20 | 5.74 s (5.74 to 5.94) |
  | 8812EU, `d1c7080` | 27 105 | 0 | 8 | 5.16 s (5.16 to 5.17) |
  | 8812EU, `1733d80` | 27 180 | 0 | 7 | 5.17 s (5.16 to 5.19) |

  Not in "lost": the frames the chip gave up on, 6 to 12 a run with either driver, nearly all as the ground stopped.

- **One run lost 381 of 6091 frames** (8812CU, `1733d80`, `8812cu-4-new`; `up` after 6.51 s). It was the PC: another session's build ran then (load average up to 24, read on the screen, not in the logs), and `now_link`'s own receive queue overflowed (`queue_full` 400; 0 in the other 37 runs). Only 2 frames arrived as a repeat, so the air was good. All ten starts were then repeated on a quiet PC (`cu2-*`, load under 3 on the screen): none lost.
- **FEC blocks not repaired,** without that run: 8812BU 3 with `1733d80`, 2 with `d1c7080`; 8812CU 4 and 10; 8812EU 5 and 1; together 12 and 13. All were counted in the first second after a start, probably where the ground joins in the middle of a block.
- **The crystal code:** with `1733d80` the 8812CU logs `crystal-cap set to 0x27 (default)` at every start, and the 8812EU `0x2b`. Upstream had not run that start on an 8812EU.
- **The 8812EU against the 8812BU,** both on this PC, no camera: `now_bench`, 800 frames a second at MCS4 for 11 s, the same driver at both ends, two runs of each. As it receives, about 7 to 8 s of them were judged: it starts later than the sender. Judged frames lost, and those that arrived only as a repeat:

  | Direction | `d1c7080` | `1733d80` |
  |---|---|---|
  | 8812EU receives, heard at −58 to −62 dBm | 4 of 12 220, 116 | 2 of 11 240, 280 |
  | 8812EU sends, heard at −34 to −37 dBm | 0 of 17 561, 13 | 0 of 17 544, 12 |

  As it sends, the 8812BU heard 123 and 107 repeats in all, mostly duplicates: the 8812EU had missed the ACK. Only as a repeat as it receives, run by run in time: 5 (old), 125 (new), 155 (new), 111 (old). It changed after the first run and stayed with the old driver too, and the card had been on its own crystal code before the first; so it is not put down to the driver, but two runs each do not rule out a small rise. The cause is unknown.
- **A run without video:** eight earlier starts of the 8812EU (`8812eu-*`) linked, but the camera's venc had been pointed at another address by a program on the network (seen on the camera; the log shows only that none came in), so they say nothing about video. They were repeated (`eu2-*`), which is what the table has.
- **Raw logs:** `bench/logs/2026-12-31-devourer-1733d80/`, with `cam.sh`, `gnd.py` and `split.py`.
- **Counterpart:** near field, one card of each kind, one channel, 14 s a run. The runs look for harm. They do not show what the crystal code changes: it outlives a session, so after the first start with `1733d80` the old driver ran on the same code. Not in these runs: the RTL8822CE, whose start changes as the RTL8812CU's does, and an RTL8812EU as the camera of `now_link`. The fpvNOW session ran the Deck's RTL8822CE as a receiver only, about 25 s with each driver: 1 of 1195 video frames with a loss with `1733d80`, 0 of 1194 with `d1c7080` (its figures, not recounted here). Sending too, 40 s with `1733d80` only: 0 of 1897.
- **Verdict:** no regression seen.

### 2026-12-31 The 10 MHz mode's last build: 20 MHz against main, and changes with an RTL8812EU as the camera (near field)

- **Setup:** #140's build (source of `083b5f6`, with #147 and devourer `1733d80`) and main `f538600`. The RTL8812EU at `7-1` as the camera, 1000-byte made-up datagrams, the RTL8812BU at `2-1` as the ground, −127 qdB, channel 132, both on the bench PC.
- **At 20 MHz the ground's crystal tracking costs nothing that shows.** Auto, 500 datagrams a second, one camera of main's build running on, the ground 70 s a run, in this order, heard at −61 to −62 dBm:

  | Ground's build | Delivered | Lost | Arrived only as a repeat | At rung 5 after |
  |---|---|---|---|---|
  | main | 34 361 | 1 | 351 | 11 s |
  | #140 | 34 212 | 1 | 326 | 8 s |
  | #140 | 34 176 | 0 | 281 | 5 s |
  | main | 34 363 | 0 | 285 | 5 s |

  The tracker moved the crystal six codes in all, 0x25 to 0x2b, and rested.
- **Changes:** 8 of 8 kept at both ends (four to 10 MHz, four back), 2 to 2.1 s after the retune. The ground then started again straight at 10 MHz from its saved width, and a scan found the camera at 10 MHz on 132 (and camera 5743 at 20 MHz on 60). At 10 MHz 11 072 datagrams delivered in 86 linked seconds, 0 lost; at 20 MHz 6491, 0 lost.
- **Raw logs:** `bench/logs/2026-12-31-m10-final/` (`cmp20.py`, `chg.sh`; `c20-*`, `chg-*`).
- **Counterpart:** near field, one pair, 130 made-up datagrams a second in the changes and no picture. An RTL8812BU keeps its code while it has power, so main's last run stood on the code #140 had worked out; its first ran on whatever was there. Other builds ran on the PC in the later runs (load to 18); the ground's receive queue never overflowed. No change on a weak signal, none with one direction dead on a radio.
- **Verdict:** no regression at 20 MHz with this card; the mode works with the RTL8812EU as the camera.

### 2026-12-31 The 10 MHz mode's last build: the RTL8812CU and the Deck's RTL8822CE as grounds (near field)

- **Setup:** #140 at `ed6e9a6`, −127 qdB at both ends. The RTL8812CU at `7-1` (USB 2) with the RTL8812BU at `2-1` as the camera, channel 132, made-up datagrams, both on the bench PC. The Deck with camera 5743 (CV610, the same commit), channel 60, run by the fpvNOW session with fpvNOW #107 as the viewer.
- **RTL8812CU, starts beside a running camera:** no old video in 8 of 8 linked and 8 of 8 view-only starts, with crystal tracking on. (Without #147's rule this card had it at every start.)
- **RTL8812CU at 20 MHz against main `f538600`,** auto, 500 datagrams a second, 70 s a run, in the order main, #140, #140, main, heard at −48 dBm: 0 of 64 076 lost with #140 and 0 of 63 900 with main; arrived only as a repeat 12 and 11; at rung 5 after 9 and 8 s against 12 and 14 s. The tracker moved the crystal from the module's 0x27 to 0x31.
- **RTL8812CU, changes:** 8 of 8 kept at both ends, 2.0 to 2.1 s after the retune; then a start straight at 10 MHz and a scan that found the camera there. **53 datagrams lost, 5 to 8 at each change,** all in the second of a retune: the RTL8812BU camera is over in 6 to 31 ms and sends before the ground hears it. None lost outside those seconds (about 16 300 delivered in all, 10 369 at 10 MHz). With the RTL8812EU as the camera (entry above), which needs 72 to 170 ms, none were lost at a change.
- **The Deck's RTL8822CE,** on its module's own crystal code (no tracking): 4 of 4 changes kept at both ends; at 10 MHz 30 fps, 1.2 Mbit/s, 0.00 % lost in every settled 5 s; 10 of 2684 frames with a loss in the run with its four changes, at the changes. The picture stopped in one 5 s step at each way back, the link was down for about a second there. Started with the camera already at 10 MHz: linked both ways, 0 of 717 frames with a loss. The fpvNOW session's figures, read again from its viewer's lines. By the link's own count 28 packets were lost in the run with four changes: 8, 1, 15 and 3 at the changes and 1 before the first; none in the start at 10 MHz.
- **Raw logs:** `bench/logs/2026-12-31-m10-final/` (`starts10.py`, `st-cu-*`, `chg-cu-*`, `c20-cu-*`); the Deck: `~/.cache/fpvnow-tmp/live/dk10-*.txt`, `dk-drv10-m1.txt`, `-m2.txt`, `drv10-m1-out.ndjson`, `-m2-out.ndjson`.
- **Counterpart:** near field, one card of each kind, and 4 Mbit/s at 20 MHz (the full rate: next entry). A pair whose crystals lie further apart than the Deck's and this camera's has not been tried without tracking, and the Deck did not scan at 10 MHz nor run with Bluetooth in use. Another build ran on the PC in part of the runs (load to 18); no receive queue overflowed.
- **Verdict:** no regression at 20 MHz with the RTL8812CU; the mode works with both cards near field.

### 2026-12-31 The 10 MHz mode's last build: an ear through a change, and 20 MHz at the full rate against main (near field)

- **An ear through a change** (fpvNOW session; #140 at `ed6e9a6` at both ends, camera 5743, channel 60, −127 qdB, fpvNOW #107 as the viewer): the RTL8812BU as the ground with the RTL8812CU as the ear, and the other way round. 8 of 8 changes kept, the ear on through all of them, 27 and 23 packets that only it heard. 13 of 2315 and 10 of 2305 frames with a loss in the runs with their four changes, at the changes but for one second with 3 lost. By the link's own count 226 packets were missing in the first run, 219 of them in the second after a change to 10 MHz, and 1 in the other. The link was down for about a second at both ways back in the first run.
- **The doubt.** Two such runs without a change lost 9 and 26 datagrams at 20 MHz, all in four single seconds (4, 5, 14 and 12). So did other runs of earlier #140 builds at the full rate, mostly with the RTL8812BU, while runs without crystal tracking had almost none, but one of them 16 in one second (`pkg-bu-d`, the RTL8812BU). The comparisons above ran at 4 Mbit/s only. So both were run in turns at the full rate.
- **RTL8812CU as the ground, RTL8812BU as the ear, camera 5743** in auto (up to the 18 000 mode, about 820 datagrams a second), 60 linked seconds a run, the camera on `f538600` for six runs and on `ed6e9a6` for four:

  | Ground's build | Runs | Video | Lost | Where | FEC blocks not repaired |
  |---|---|---|---|---|---|
  | #140 | 5 | 245 440 | 9 | in one second | 1 |
  | main `f538600` | 5 | 245 939 | 8 | in one second | 2 |

- **RTL8812BU as the ground, RTL8812CU as a made-up camera,** channel 132, in the order #140, main, main, #140, #140, main. The rate goes to 13.4 Mbit/s once the link stands at rung 5; counted in those seconds, about 31 a run:

  | Ground's build | Runs | Delivered | Lost | Arrived only as a repeat |
  |---|---|---|---|---|
  | #140 | 3 | 131 583 | 1 | 581 |
  | main `f538600` | 3 | 130 198 | 2 | 559 |

  In #140's first run the tracker moved the crystal nine codes, 0x25 to 0x1c, before the full rate began. A first run with main (`pilot-*`), on the code from before, lost 6 of 43 400 in six single seconds; it is not in the table.
- **At a start with an ear** the ground's own receive queue overflows while the ear comes up (`queue_full` about 4700 with the RTL8812CU as the ear, 855 to 935 and once 1464 with the RTL8812BU), with main `f538600` as well. None after that.
- **Raw logs:** `~/.cache/fpvnow-tmp/repin-live/logs/` (`ear-*`, `ab*`, `ac*`, `pkg-*`; `ab1` and `ab4` are void, the viewer passed an option main does not know); `bench/logs/2026-12-31-m10-final/` (`cmpfull.py`, `full-bu-*`). `void-overload/` there is a first try that sent 14.6 Mbit/s from the start: the link never left rung 1, with either build, and it shows nothing.
- **Counterpart:** near field, one pair of cards. The RTL8812BU keeps its code while it has power, so all of main's runs in the table stood on the code #140 had worked out in the first. The tracker had come to rest before the full rate began, so these runs compare two builds at rest on nearly one code. The RTL8812BU with camera 5743 on channel 60, where most bursts were seen, was not compared in turns. In the ten runs with the RTL8812CU the bursts were mostly absent, with either build.
- **Verdict:** an ear works through a change of width. The bursts are not explained. They also come without crystal tracking (`ac2`, `pkg-bu-d`), so it is not needed for them; whether it adds to them is not shown: one burst with each build in five runs, and none in the RTL8812BU's. (Tracking on against off was run afterwards: next entry.)

### 2026-12-31 The short loss bursts at 20 MHz: crystal tracking on against off, a silent listener, channel 60 against 132 (near field)

- **Setup:** camera 5743 (RTL8733BU, #140 at `ed6e9a6`, auto, up to the 18 000 mode, about 820 datagrams a second), the RTL8812BU as the ground, −127 qdB at both ends, 60 s a run, 58 s of it at 700 datagrams a second and more (rung 5 came after 5 to 13 s). Tracking off is a bench-only build of `49f6366` with one switch, not in main; it stops the tracker and does not put the crystal back. "Lost" is the camera's own count over the whole link; a burst is 5 or more lost within half a second. From 22:55 on every run had a listener beside it: the RTL8812CU, sending nothing (devourer's `rxdemo`, every frame, broken ones too).
- **Results:**

  | Runs, in turns | Time | Runs | Delivered | Lost | Bursts |
  |---|---|---|---|---|---|
  | channel 60, tracking on | 22:40 to 22:54 | 6 | 287 530 | 37 | 3 |
  | channel 60, tracking off | the same | 6 | 288 110 | 59 | 5 |
  | channel 60, tracking on | 22:56 to 23:11 | 6 | 287 189 | 11 | 1 |
  | channel 132, tracking on | the same | 6 | 287 905 | 0 | 0 |
  | channel 60, the Wi-Fi of the PC and the Deck on | 23:12 to 23:19 | 3 | 144 225 | 1 | 0 |
  | channel 60, both off | the same | 3 | 143 924 | 1 | 0 |

  Three more runs with tracking on, not in the table: a trial of 20 s with one burst (11 lost), and with the listener one of 68 s with 1 lost and one of 14 s with none.
- **In a burst** 8 to 14 datagrams go within about 0.2 s. The camera's airings go up and its chip gives frames up; its host drops none, and its queue stays short. The FEC repairs only part of it: 63 of the 92 lost in the bursts of the 12 on/off runs were still missing behind it.
- **One burst was heard by the listener** (`c-01-60`, 22:57:31), in two stretches of 54 and 23 ms with about 9 ms of clean air between. The camera repeats its frames up to the limit, at an unchanged level, but their SNR at the listener falls from 65 to between 8 and 46. For about 37 of the 54 ms, in eight holes, the listener heard nothing; that the camera sent then too is inferred. (Holes of over 3 ms make up half of the time before the burst as well, but none of those some 1300 ends in a repeat, and all eight here do: the listener missed tries, or the camera held them back.) The ground's own ACKs are damaged too: the 3 inside the stretches and the one at the edge of the second have an SNR of −6 to 13, against a normal 30. Of 931 261 others in 20 listener files one has less than 20. A fault in the camera's transmitter does not explain that, so it points to another signal on the channel, one the camera did not wait for. No intact foreign frame was decoded in it. Two things do not fit in cleanly: one data frame of the ground inside the second stretch had a normal SNR (56, with a worse EVM, −48 against −57), and one broken frame there was stronger than the camera (1851 bytes, RSSI 68 against 60 to 62), which may be a false decode.
- **Why the camera does not wait** (read in the code, not measured): devourer leaves the RTL8733B's energy detection at a level that never triggers (`0x84c` = `0xffff5555` in its BB table), where the maker's driver sets a live one (`phydm_edcca_thre_calc_jgr3`). How strong the signal was at the camera is unknown, so a live level might not have made it wait either. And it may do harm: upstream measured an RTL8812AU that delivered 6 to 16 % with it and 95 % without (devourer #428). All 8 tries of a large frame at MCS5 are over in about 5 ms (163 bytes: about 1 ms), so a longer disturbance takes them all.
- **Also seen, apart from the bursts:** at least 9 of about 680 000 frames the listener heard stayed without an ACK through all their tries, though every try was clean there (that is how they were picked): three of 163 bytes in BCC, six of 1053 to 3738 bytes in LDPC. `acks.py` prints 223; the other 214 are the ground's shutdown at the end of a run, taken out by hand. The listener missed about a quarter of the frames. Cause unknown.
- **Raw logs:** `bench/logs/2026-12-31-bursts/` (`pilot-*`, `r-*`, `l1-*`; `count.py`, `stretch.py`, `acks.py`), `~/.cache/fpvnow-tmp/bursts/` (`c-*`, `w-*`; `w-07` was broken off).
- **Counterpart:** one burst heard, so the cause rests on one event, and the sender is unknown. A source in or at the PC that reaches both cards is not ruled out. The bursts all but ceased when the listener came in: 9 in about 730 linked seconds on channel 60 without it (22:40 to 22:54), 1 in about 790 with it. That is hardly chance, and time and the listener cannot be told apart. So the channel comparison (1 against 0) and the Wi-Fi comparison (0 against 0) show nothing. The off runs stood on the code the tracker had set, and it moved only 4 times in the on runs: this compares a tracker nearly at rest with none, not with the factory code. At −127 qdB the link has no margin against ordinary traffic in the room; these rates say nothing about flight.
- **Verdict:** the bursts do not need the crystal tracker at work, and nothing suggests that it adds to them (3 with, 5 without; a split like that comes by chance about 7 times in 10). A foreign signal on channel 60 is the best supported cause, not proven. No change to the link or the driver was made for it.
