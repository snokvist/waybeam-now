# waybeam-now bench record

The six cells of `docs/ARCHITECTURE.md` §11, in the order they can kill the
design, and the record of every run. `## Results` is the record: append,
never rewrite. A result that overturns a §9 guess changes that row in
ARCHITECTURE.md in the same commit, and stops for the operator before any
design change.

## Rig

- Host: the x86 dev host (.242). Both ends run on it as separate processes,
  one adapter each, so `lat_us` (handover to delivery, one monotonic clock)
  is meaningful. At most two adapters plugged at once.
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

## Results

<!-- One entry per pair and cell:
### YYYY-MM-DD cell N: <sender chip> → <receiver chip>
- Adapters: <chip VID:PID@bus-port> ×2, channel, txpwr, commit.
- Raw logs: bench/logs/...; reduced with tools/summarize.py.
- Numbers (recounted from the per-second lines).
- Counterpart: what could make these numbers wrong.
- Verdict against the cell's kill line.
-->
