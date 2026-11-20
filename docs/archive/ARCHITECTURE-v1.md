# waybeam-now: architecture, first design (archived)

> **Superseded on 2026-11-20** by the redesign in `docs/ARCHITECTURE.md`.
> Kept so the section numbers that `docs/BENCH.md` cites before that date
> still resolve. Nothing here is current.

Status: **design; first build in progress** (the pure core and the cell 1/2
bench tool; bench record in `docs/BENCH.md`). Outage handling revised
2026-11-20 by operator ruling (sections 5.2, 5.3, 5.5, 6 and 9). Imported from waybeam-p2p
PR #23 at `6399927`, where its design history lives. From a design
discussion on 2026-11-19, revised after two independent reviews and a survey
of what devourer offers. Rows marked D are the operator's rulings. Every
other number is a best guess with the bench cell that would overturn it
(section 9); none is measured for this design. The wire format is in
`docs/WIRE.md`.

## 1. What it is

A strictly 1:1 link layer in the spirit of ESP-NOW: no association, a peer is
an address, and delivery is the chip's own hardware ACK and retry. It carries
opaque datagrams, picks its own rate, and states its capacity. It knows
nothing about video or encoders.

It is for **low to medium range, with robustness, low latency and
versatility**. It sits beside the range-first links (p2plink here,
waybeam-link) and does not replace them. p2plink is 8.7k lines of source and
waybeam-link about 41k; most of that is FEC, ladders, multi-ear merge and
encoder policy, which this design does not have.

Not in scope: maximum range, RX diversity, spectators, FEC, software ARQ,
encoder control, channel switching, rate or capability negotiation,
fragmentation, USB batching.

## 2. Decisions (operator, 2026-11-19)

| # | Decision |
|---|---|
| D1 | Strictly 1:1. |
| D2 | Main goal: low-latency video, with link rate and sender throughput adapting automatically. |
| D3 | A pure link layer that only states its capacity. No encoder knowledge, no calls into applications. |
| D4 | Sender applications are steered by pluggable adaptors, one per application, outside the link. |
| D5 | Backpressure is not the feedback lever: it causes delay and frame decimation. (Clarified 2026-11-20: backpressure inside the link is allowed; it must not be the way the encoder learns to slow down. That is the capacity statement.) |
| D6 | Rate goal: the fastest rate that works, plus one robustness lever. |
| D7 | Publish one capacity figure. (First ruled as an instantaneous and a sustained figure; the sustained one was dropped once every rate carried the cap. 2026-11-20: the figure is the cap or 0, link up or down; it never follows the radio, §6.) |
| D8 | Adaptors are separate processes; the boundary must be lean (low-power embedded). |
| D9 | Its own repository, `snokvist/waybeam-now` (2026-11-19; first ruled: inside waybeam-p2p). |
| D10 | Target adapters: RTL8733BU, RTL8812BU, RTL8812CU, RTL8812EU. The protocol works on their lowest common denominator. |
| D11 | Not a range link: low to medium range with robustness, low latency and versatility (sender-application agnostic). |
| D12 | The local interface is Unix datagram sockets. No shared memory in the link. (2026-11-20, for now: an output may also be UDP, `udp://A.B.C.D:PORT`, so a reader that takes only UDP, such as waybeam-hub's RTP input, is fed with no relay. Inputs stay Unix.) |
| D13 | Two streams, video and one control stream, strict priority, control first. |
| D14 | Throughput is capped at 8 Mbit/s, as an architecture limit. (First 12 to 20, then 10.) |
| D15 | Keep optionality to a minimum. Rates that cannot carry the cap are cut; the rate then selects only overhead and latency, not throughput. MCS2 stays in the list as the floor. |
| D16 | Receipts and control always go at the floor rate. |
| D17 | The RTL8812BU is assumed to work as a sender; trials will prove or disprove it. |
| D18 | The open questions are closed with best guesses so a build can start; the bench decides. |
| D19 | Transmit power is fixed: one level, set by the operator. (First ruled as part of the automatic negotiation; dropped to keep the link lean and its fade margin whole.) |

## 3. Radio mode and rate list

**One stream, HT rates, 20 MHz, BCC, long GI, on 5 GHz.** Nothing is
negotiated.

- The RTL8733BU has one stream, no LDPC and no short GI (devourer
  `docs/rtl8733b.md`), and the RTL8812BU is listed as a one-chain part
  (devourer `README.md`). That sets the ceiling for all four.
- 5 GHz only: the one RTL8812EU board characterised could not be decoded
  when transmitting on 2.4 GHz, under the vendor driver as well; one later
  run decoded about half its beacons (`docs/8822e-quirks.md`). Counterpart:
  the 8733BU has an unexplained lower duty on 5 GHz, 77 % against 96 % on
  2.4 GHz (`docs/rtl8733b.md`).
- No 40 MHz, VHT, second stream, LDPC, SGI or A-MPDU. Each is missing or
  troubled on at least one of the four (section 8).

**The rate list is MCS2, MCS3, MCS4, MCS5** (D15). A rate is in the list if
the cap fits in 70 % of its air. Airtime arithmetic, redone independently by
the second review: HT-mixed, 1400-byte payload plus 36 bytes of headers, ACK
at 6 Mbit/s, 197.5 µs of fixed overhead per packet. **Estimates.**

| Rate | Modulation | Per packet | Clean-air ceiling | Air used at 8 Mbit/s | In the list |
|---|---|---|---|---|---|
| MCS0 | BPSK | ~1.97 ms | ~5.7 Mbit/s | cannot carry it | no |
| MCS1 | QPSK | ~1.08 ms | ~10.4 | 77 % | no |
| MCS2 | QPSK | ~0.79 ms | ~14.2 | 56 % | floor |
| MCS3 | 16-QAM | ~0.64 ms | ~17.5 | 46 % | yes |
| MCS4 | 16-QAM | ~0.49 ms | ~22.7 | 35 % | home by default |
| MCS5 | 64-QAM | ~0.42 ms | ~26.6 | 30 % | yes |
| MCS7 | 64-QAM | ~0.37 ms | ~30 | 27 % | no: nearly no gain over MCS5 |

At 10 Mbit/s MCS2 sat at 70.5 %, right on the test, and the second review
would have dropped it. At 8 it has 44 % of the air spare, which is room for
about 1.25 airings per packet inside the 70 % share. The estimate can still
be wrong: 1000-byte packets or a responder that needs many retries move it
by ten points or more. Cell 2 decides: MCS2 stays if it delivers at least
11.5 Mbit/s saturated toward every responder.

What the cut list buys:

- **Capacity does not change when the rate does.** Every rate carries the
  cap, so a rate step is invisible to the encoder: no bitrate write, no
  keyframe.
- **The rate selects overhead and latency only.** That is the robustness
  lever (D6): the operator sets a **home rate**. A higher home drains a
  frame faster with less signal margin. The loop drops to the floor when the
  link is in trouble and climbs back to home, never above it.

| Home | 10 KB frame (8 Mbit/s at 100 fps), sent back to back | Margin given up against MCS2 |
|---|---|---|
| MCS2 | ~6.3 ms | none |
| MCS3 | ~5.1 ms | ~3 dB |
| MCS4 | ~3.9 ms | ~7 dB |
| MCS5 | ~3.4 ms | ~11 dB |

What it gives up: the limp range. MCS0 and MCS1 could still pass a few
Mbit/s for another 2 to 5 dB of path loss. Below its floor this link breaks
up instead (D11).

## 4. Shape

```
 sender app --datagrams--> [ waybeam-now ] ==DATA, hardware ACK==> [ waybeam-now ] --datagrams--> receiver app
     ^                       |  rate loop  <----RECEIPT, 40 Hz----    |
     | app's own API         v
   adaptor <---- capacity statement (datagram)
```

Both ends run the same program. Nothing flows from an adaptor to the link.

## 5. The link

### 5.1 Frames

- DATA: unicast, ACKed by the peer's chip. RECEIPT: group-addressed, one
  airing, never ACKed. A trial copy (section 5.3) is a DATA frame sent
  group-addressed.
- Header, 12 bytes: version, type, stream bit, trial flag, epoch, and a
  per-direction frame counter stamped when the frame is handed to the radio.
  Field by field in `docs/WIRE.md`.
- **One datagram is one frame.** Maximum 1420 bytes; larger is rejected and
  counted. waybeam_venc's packets are at most 1412.
- The epoch is a random value drawn at process start and never changed. A changed epoch resets the
  receiver's state for that peer (waybeam-p2p `docs/DESIGN.md`, "RX merge", is the
  precedent).
- The receiver delivers a frame only if its counter is above the highest
  seen, which also drops the duplicates hardware ARQ produces.
- Addresses are derived from a configured link id plus a role bit and armed
  with `SetAckResponder`. Not the factory MAC: same-model modules can share
  one (waybeam-p2p `docs/DESIGN.md`), and two pairs on a channel would ACK each other.

### 5.2 Delivery, deadlines and priority

- Delivery is the chip's ACK with a retry limit of 16, pinned at the frame's
  own rate (`RetryFallback::Off`; the 8733BU does this by construction).
  The worst case is 17 airings: about 10 ms at MCS4 and 15 ms at MCS2. That
  is the longest one frame can hold up the ones behind it.
- **A frame handed to the chip cannot be recalled or overtaken.** The send
  call returns when the chip's FIFO admits the frame, not when it airs, and
  one 8812CU admitted 257 one-kilobyte frames before refusing more. Deadline
  and priority are only real while that FIFO is shallow. Two things keep it
  so:
  - a **pacer**: each frame is handed over no sooner than the modelled
    airtime of the one before it, at that frame's own length and rate,
    with a burst of two;
  - an **in-flight bound**, checked before every handover: frames handed
    over minus the highest counter the last receipt reported. At 32, DATA
    handover stops until a receipt shows it back under, or shows the peer
    hearing this end with nothing more delivered, in which case the missing
    frames are written off. The pacer is a model; this is the check on it.
    The exact rule is in the wire spec, section 8.
  - The bound is what makes the four chips behave alike (D10). Checked only
    on receipt arrival, as first designed, it never tripped in a fade: the
    RTL8733BU blocked the send at about 16 frames, the RTL8812BU admitted
    121, and after a 0.5 to 1.5 s outage the 8812BU delivered video up to
    about 1.1 s old against the 8733BU's 0.15 s (`docs/BENCH.md`, finding
    A). Checked before every handover, both hold at most 32 and resume with
    fresh frames (simulated, not yet on air).
  - The chips can also expire queued frames by age (register 0x0426 enable,
    0x04C0 lifetime, 256 µs units), but only on the four AC queues. devourer
    puts data on the management queue on the 8733B and 8822B, so using it
    needs a devourer change upstream first. Not used yet. Measured
    2026-11-20 on the 8733BU and 8812BU (`docs/BENCH.md`): BE with a
    30 ms lifetime and its EDCA set to TXOP 0 and CWmax = CWmin retries as
    fast as the management queue (9.3 against 8.4 ms per 17-airing chain)
    and holds handover→delivery to 30 ms with a deaf peer on both chips.
    Without that EDCA, BE chains take 64 to 96 ms.
- Expiry and priority apply to the link's own queue, ahead of the pacer. A
  video datagram older than 60 ms, or a control datagram older than 200 ms,
  is dropped and counted. Order: receipts, control, video.
- Receipts and control go at the floor rate (D16). The link does not police
  the control stream; a control source that floods starves video.
- The link does not police the cap either. A sender above 8 Mbit/s is
  carried while the rate in use has the air for it, and shows up in
  `queue_ms` and `expired` when it does not.
- Carrier sense stays on and the two directions share the air through it.
  Nothing else is done about sharing.

### 5.3 The receipt and the rate loop

The receiver sends a RECEIPT every 25 ms whether or not it received
anything. At 714 frames a second that is about 18 frames an interval, under
the in-flight bound of 32; at 100 ms it would be 71 and the bound would
throttle the cap. About 0.9 % of the air in each direction. Cumulative counters, so one lost receipt costs nothing:

- its own epoch and the epoch it holds for the peer;
- the highest frame counter seen;
- unique frames received, and how many of those arrived first as a copy
  with the 802.11 Retry bit set;
- trial copies received;
- how many intervals ago it last heard the peer.

The sender works only with the differences between receipts, so both sides
count at the same point of the stream. Frames sent beyond the highest
counter and more than 100 ms old (four intervals) count as lost.

The loop governs video only; everything else is at the floor. First match
wins:

| Event | Action |
|---|---|
| Start, link up, or no video sent for 1000 ms | floor rate |
| No receipt for 300 ms | floor |
| 2 frames lost in 100 ms, or a retry share of 20 % or more over at least 32 frames, counting only intervals whose receipt followed the one before without a gap in sequence and said `heard_ago` 0 | straight to the floor; no trials for 2 s |
| Not at home, and trials allowed | one batch of 8 trial copies per 100 ms at the next rate up |
| The last three batches delivered at least 22 of their 24 copies | step up one rate |

Loss in an interval after a receipt gap, or while the peer had stopped
hearing this end, is an outage, not a sign the rate is too high, so it does
not step the rate down.

A trial copy is an extra copy of a real video frame, group-addressed and
aired once. It cannot be a unicast: on these chips a unicast always solicits
an ACK and would burn the whole retry chain ahead of video
(devourer `src/RadiotapBuilder.h`). A copy that arrives first is delivered
like any other. Trials cost about 4 % of the air and test the forward path
only.

### 5.4 Transmit power (D19)

Fixed. One level, set once at bring-up with `SetTxPowerOffsetQdb`, in
quarter-dB units relative to devourer's default for the chip, which is the
default here too. Like the cap, it is chosen once and not adapted.

- **Choosing it.** Each end logs, once a second, the mean RSSI of the
  frames it hears from the peer. Set the other end's power so that at the
  longest working distance that reading is about 15 dB above the home
  rate's minimum sensitivity: -62, -59, -55 and -51 dBm for MCS2 to MCS5.
  Closer than that the link simply has margin to spare.
- **At arm's length** a receiver can overload; set the power low for bench
  work. p2plink's bench ran clean at -31 dBm.
- What a unit of the setting is worth differs by chip (section 8), so set
  it by the logged RSSI, not by the number.

An automatic power loop was designed and withdrawn. It would have saved
little battery (devourer calls power a strong link lever but a weak energy
lever), worked only on links of tens of metres, given up fade margin, and
rested on a knob whose step varies about fourfold across the four chips.

### 5.5 Link up and down

- **Up:** a receipt arrived within the last second, and it says the peer
  heard this end within the last second (`heard_ago` of 40 or less). From
  down, the receipt must say `heard_ago` 1 or less: a receipt that sat in
  the peer's chip through a fade carries old news and must not raise the
  link only for the next fresh one to drop it.
- **Down:** otherwise. DATA stops and the video queue is flushed, counted
  in `expired`, so the link comes back with fresh video rather than up to
  60 ms of old; receipts keep going, since they solicit nothing. This covers the peer that is gone and the peer that hears nothing
  from us, which waybeam-link records as an open hole in its own guard
  (`docs/findings.md`).
- A send that has not returned for 2 s, a frame counter about to wrap, or a USB device that has gone, ends the process. A
  supervisor restarts it. The radio driver's receive loop does not notice a
  vanished device on its own (waybeam-p2p `docs/DESIGN.md`).

### 5.6 Process model

- A reader thread drains the input sockets into bounded queues (video 128
  datagrams, control 32), independent of the sender thread. A full queue
  holds its stream: the reader stops reading that socket until there is
  room, so the application's send waits; the other stream is not held. The send call
  runs with `no_cancel_multipkt`, as p2plink does to avoid a TX wedge seen
  on an 8822EU. With it a send on the 88x2 parts has no timeout, and on the
  8733BU it is bounded at 100 ms. A shared thread would hold the input for
  every send, however much room the queues had.
- Received datagrams and the capacity statement are written without
  blocking, with a drop counter, and never from inside the radio's receive
  callback. A slow receiving application would otherwise stall the chip's
  FIFO, the chip would stop ACKing, and the sender would read radio loss.
- The link makes no device calls after bring-up. devourer's own threads
  still write registers every 2 s or so; cell 2 looks for a latency spike at
  that period.

## 6. The capacity statement

One fixed, versioned record, sent as a datagram to a short configured list
of socket names every 100 ms (every fourth receipt interval, WIRE §9). A reader that is absent or full
misses one; the next carries the whole state. Its absence means the link
process is gone.

| Field | Meaning |
|---|---|
| link | up or down |
| capacity_kbps | video capacity: the cap while the link is up, 0 while it is down |
| queue_ms | age of the oldest datagram in the video queue |
| expired | cumulative video datagrams dropped at their deadline (or flushed at link-down) |

The capacity never follows the radio (operator, 2026-11-20): it is the cap
while the link is up and 0 while it is down, nothing in between. Every rate
carries the cap (D15), so only a link at the edge of its range cannot, and
waybeam-now is not a range link. There, video backs up and expires at its
deadline, which `queue_ms` and `expired` show, until the radio recovers or
the link goes down. (First built with a "short" state that lowered the
figure to the delivered rate when even the floor could not carry the cap.
It could only learn the radio's limit by overshooting it, so with an encoder
that obeyed it, it flapped, and each change costs a keyframe. Dropped.)

So the encoder is never disturbed by the link: not by a rate step, a frame
burst, a keyframe or a weak radio. waybeam_venc takes about 0.5 s to settle
a bitrate write and emits a keyframe when it does; with this rule it never
has to.

## 7. Local interface, adaptors and configuration (D12)

| Socket | Direction | Carries |
|---|---|---|
| video in, control in | application to link | one opaque datagram per frame |
| video out, control out | link to a configured name, or `udp://A.B.C.D:PORT` | one received datagram each |
| statement out | link to configured names | the capacity statement |

- One socket per stream, so a datagram needs no waybeam-now header and an
  application needs no waybeam-now code. waybeam_venc's `unix://` output
  feeds the video socket unmodified: `outgoing.server=unix://NAME` sends to
  the abstract name NAME, which `now_link --video-in @NAME` binds. Its
  1400-byte RTP payload is a 1412-byte datagram, inside WIRE §4's 1420.
- A Unix datagram sender waits when the receiver's queue is full, which UDP
  does not. The queue is `net.unix.max_dgram_qlen`, 10 by default, read when
  the receiving socket is created. The link warns when it is below 256,
  waybeam_venc's own figure. Time a datagram waits there is not counted in
  its deadline or in `queue_ms`; the queue depth bounds it, and the link
  counts each time it holds a stream (`held_video`, `held_control`).
- An adaptor is a small program for one application: it reads the statement
  and applies that application's rules. waybeam_venc needs none (operator,
  2026-11-20): its bitrate is set at or below the cap, the figure is only
  the cap or 0, and it always runs intra refresh with slices, so a link
  coming back up needs no keyframe request.
- Configuration is command-line flags only: adapter, channel, link id, role,
  home rate, TX power (default: devourer's default for the chip), socket
  names. The home rate is the only tuning knob.

## 8. What devourer records for the four adapters

One unit each on a near-field bench; a second unit of the same part is not a
replicate. Sources: devourer at commit `182e344`, where these citations were
checked: `docs/scheduled-mac.md`, `docs/rtl8733b.md`, `src/AdapterCaps.h`.
The vendored copy is now `3855c89` (2026-11-20, `third_party/README.md`).
waybeam-link vendors an older devourer.

| Adapter | Answers ACKs | Solicits ACKs as sender | Notes |
|---|---|---|---|
| 8733BU | Works: 1725/1725 at retry 12, mean retries 0.00; 83 to 85 % single shot | Works: 1.03 airings per frame with a responder, 12.9 without | No `tx.report` at all |
| 8812BU | Works: 98 % single shot | Two readings: ACK recognition 0.12 to 0.91 between runs at about 37 frames a second; and about 680 frames a second in duplex with every frame reported. Assumed to work (D17); cell 3 decides | `tx.report` on 0.86 of frames |
| 8812CU | Works: 69 % single shot | Works: 1.00 at 0.24 mean retries | |
| 8812EU | Works: 98 % single shot | No devourer row; p2plink's soak shows probe ACK rates of 1.000 and 0.998 | Can stall a send on 5 GHz |

- A single-shot rate does not predict airings: the 8733BU reads 83 to 85 %
  single shot and 0.00 mean retries in closed loop. Cell 2 counts copies per
  frame for every pair.
- **The rate sensor cannot be `tx.report`:** none on the 8733BU, and a chip
  ceiling of about 1.3k reports a second. Hence the receipt.
- **Retry limit 16.** devourer's sweep against a busy peer left 0.26 % of
  frames undelivered at limit 3, 0.03 % at 8 and 0.00 % at 16, at 5.4 % more
  retry air and a flat queue-time p99, and recommends 16 on an ARQ link. At
  714 packets a second, 0.03 % is a broken frame every 5 s. Counterpart:
  near field, one collision regime; and waybeam-link measured that with no
  peer answering, 8 cost 2.2 times the air of 3 for nothing. Section 5.5
  bounds that case to one second.
- **Build.** This repo builds the 8733B, 8822B, 8822C and 8822E backends
  and nothing else. `src/radio.cpp` is a fork of waybeam-p2p's (which is
  tied to p2plink's header and hard-wires retry 3): retry limit 16, retry
  fallback off, a 20 MHz tune, and the ACK responder on the derived address
  instead of the factory MAC. The core is targeted at about 1.5k lines.

Considered and left out: `tx.report` (per-chip path), A-MPDU (8 % worse on an
ACKed link at MCS3, not ported on the 8733BU), 40 MHz (per-unit gain floor
and no retry ladder on the 8822C), USB batching (its gains were measured at
1750 and 2140 frames a second; at this link's 714 it is worth about 7 points
of a CV610 core and 2 on the SSC338Q, and its boundary case is verified on
the 8733BU only), busy-airtime sensing, in-chip queue priority, carrier
sense off (not possible on the 8733BU), narrowband, hopping, and automatic
or per-packet power (section 5.4).

The power setting as devourer records it, per 8 quarter-dB units, nominally
2 dB:

| Adapter | What 8 units are worth | Notes |
|---|---|---|
| 8733BU | about 1.8 dB, about 1 dB at the bottom | Its default is a 16 dBm safe setting, not a factory calibration. A unit without that calibration has no actuator |
| 8812BU | about 2 dB | The only one of the four measured at its nominal step |
| 8812CU | about 2.6 dB | Its default is a fixed reference 40 units above zero, so nothing below -40 moves |
| 8812EU | 2.4 to 7 dB, steepest near its default | devourer: "controllers should calibrate their own dB-per-step or use ground RSSI" |

Sources: `docs/rtl8733b.md` ("Runtime TX power"), `docs/8822e-quirks.md`,
`src/jaguar2/RtlJaguar2Device.cpp` and `src/jaguar3/RtlJaguar3Device.cpp`
(the `TxPowerCaps` comments). One unit each.

## 9. Best guesses and what overturns them

| Guess | Value | Overturned by |
|---|---|---|
| Rate list | MCS2 to MCS5 | Cell 2: MCS2 under 11.5 Mbit/s saturated toward any responder. Then MCS3 to MCS5 |
| Home default | MCS4 | Cell 6 |
| Retry limit | 16 | Cell 2: worst chain over 20 ms on any sender. Cell 5: control starved by an intermittent peer. Then 8 |
| Receipt interval | 25 ms (2026-11-20; was 100 ms) | Cell 4: receive cost on the SSC338Q or CV610 too high. Cell 5: reaction too slow |
| Step-down trigger | retry share 20 % over 32 frames, or 2 lost in 100 ms; not after a receipt gap or `heard_ago` above 0 | Cell 6 |
| Climb | 8 trials per 100 ms, 22 of 24, 2 s hold-off | Cell 2 or 6: more than one step-down within 10 s of a climb |
| Receipt silence | 300 ms to the floor, 1000 ms to down; up again only on `heard_ago` 1 or less | Cell 5 |
| Video deadline | 60 ms (p2plink's bound) | `expired` rising on keyframes with real waybeam_venc |
| Control deadline | 200 ms | Cell 5 |
| In-flight bound | 32 frames, checked before every handover (2026-11-20; was once per receipt) | Cell 2: submit-to-air latency. Cell 3: handover stopping below the cap with a live peer |
| Queues | video 128, control 32, receive side 128 | Cell 4 |
| Air sharing | carrier sense on, nothing else | Cell 5: control loss above 0.1 % with video at the cap |
| Blocking send | `no_cancel_multipkt` on, exit after 2 s stuck | Cell 2 or 5: a send stuck over 2 s with the peer alive |
| No fragmentation | 1420-byte maximum | A real sender that cannot emit datagrams that small |
| No USB batching | off | Cell 4: CPU on the CV610 too high |
| TX power | devourer's default for the chip | A receiver overloaded at the working distance, or logged RSSI short of the target at the longest one |
| In-flight write-off | when stopped, the peer hears this end and `highest` stands still (2026-11-20; was a 500 ms timer) | Cell 5: DATA still stopped after a peer returns |
| Capacity figure | the cap while up, 0 while down; no "short" state (2026-11-20) | A deployment that needs range: video breaking at the edge where a lower bitrate would carry it |
| How it is built | its own repo, one binary, flags for configuration | A second consumer that needs to embed it |

Not shown by any of this: every delivery number quoted here is near field
and none is video. waybeam-link's hardware-ACK bench took unicast failures
from 2796/2796 to 48/2790 with a responder armed; under its deployed stack
the same link read 3.2 %, then 2.1 % over a soak, suspected to be returns
landing while the peer transmits video. That is this design's control
direction. The control stream is also unauthenticated: pairing and
encryption are deferred but required before flight (waybeam-p2p's `auth.h`, `keyfile.h`
and `docs/WIRE_V2.md` are there to draw on).

## 10. Guardrails

- One short rate list in which every entry carries the cap. No negotiation,
  no per-chip path in the rate loop.
- One sensor: the receipt.
- Two streams in strict priority, a pacer, and no scheduler beyond that.
- One kind of local interface. Nothing flows from an adaptor to the link.
- One tuning knob: the home rate. Power is set once.
- A core of about 1.5k lines beside the radio glue. If it doubles, ask what
  crept in.

## 11. Bench cells that can kill the design, in order

1. **The Retry bit:** set by each of the four as sender, seen by each as
   receiver. It is the loop's only margin signal.
2. **Saturated 1400-byte unicast** from each sender chip, at each rate,
   toward each responder, with the pacer and the in-flight bound switched
   off and in-flight only logged: goodput against section 3, copies per frame,
   submit-to-air latency, the worst retry chain, and retries really pinned
   at the frame's rate (unproven on air for the 8812BU's die).
3. **The RTL8812BU as sender** (D17): 720 unicast frames a second at MCS4
   with its receive loop running, for 10 minutes, in-flight under 16.
4. **Receive-callback and socket cost** on the SSC338Q and CV610.
5. **A dead peer, a deaf peer and an intermittently heard peer** at video
   packet rates, with control running the other way.
6. **The envelope:** an attenuation sweep of video-shaped traffic with
   p2plink as the reference. Expect break-up about 5 dB before p2plink's
   lowest rate (MCS2 against MCS0). More than 10 dB short reopens the floor
   rate, not FEC. Log the RSSI each chip reports along the sweep: it is what
   the operator sets power by.

## 12. Where a build starts

1. Done: the four backends on, the radio glue forked from waybeam-p2p
   (`src/radio.cpp`).
2. Done: the smallest thing that runs cell 1 and cell 2 (`now_bench`):
   unicast DATA with the counter and epoch, the receipt, the pacer and the
   in-flight bound, to `docs/WIRE.md`.
3. Done for what exists: the pure parts (frame codec, receiver rules,
   sender arithmetic, pacer, rate loop) have headless tests under `tests/`,
   including the wire spec's byte examples and every §5.3 rule.
4. Done (2026-11-20), after cells 1–2 reported: the rate loop and trial
   batches (`include/now/rate.h`, `now_bench --loop`).
5. Done (2026-11-20): the link over Unix datagram sockets, both streams
   (`src/now_link.cpp`, `include/now/queue.h`, `include/now/sockets.h`).
6. Done (2026-11-20): the capacity statement (`now_link --statement-out`;
   the cap while up, 0 while down).

Sources outside this repo, for anyone checking a citation: waybeam-p2p
(`docs/DESIGN.md`, `include/p2p/`, `src/radio.cpp`), waybeam-link
(`docs/findings.md`, `docs/review-log.md`) and waybeam_venc (`README.md`,
`src/output_socket.c`, `documentation/ADAPTIVE_FRAME_GATE_PLAN.md`, read at
0.86.5, commit `f1085cb`). The two review reports and the devourer survey
behind this revision were not saved; their conclusions are in this doc.

## 13. Prior art

Prior art for a link that states capacity while the application adapts:
3GPP's recommended bit rate, DLEP (RFC 8175), WebRTC's target rate,
mac80211's expected throughput. Cited from memory.
