# waybeam-now wire format, version 1

The byte-level companion to `docs/ARCHITECTURE.md`, which says why. This says
what goes on the air and on the local statement socket, and the state each
end keeps to produce and read it. All multi-byte fields are little-endian.
Codec and receiver/sender rules: `include/now/`, tested against section 10.
On the radio: see `docs/BENCH.md`.

Amended 2026-11-20 by operator ruling, before any deployment, for outage
handling: the receipt interval is 25 ms (was 100), the in-flight bound is
checked before every handover, the write-off follows the receipts instead of
a 500 ms timer, tail loss waits four receipts (100 ms, as before), and trial
batches open at most every 100 ms. No byte changed.

## 1. Addresses

Both ends are configured with the same 16-bit `link_id` and with different
roles, 0 and 1. Every address is derived from those; the adapter's factory
MAC is never used.

| Address | Bytes | Used as |
|---|---|---|
| node address, role r | `02 57 4E <id hi> <id lo> <r>` | a node's own address |
| group address | `03 57 4E <id hi> <id lo> FF` | destination of frames that must not be ACKed |
| link address | `02 57 4E <id hi> <id lo> FF` | addr3 of every frame |

Each node arms the chip's ACK responder on its own node address
(`SetAckResponder`) after bring-up, and uses that address as addr2.

## 2. 802.11 encapsulation

A non-QoS Data frame, 24-byte header, as p2plink uses (waybeam-p2p `include/p2p/wire.h`).

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 2 | frame control | `08 00`: Data, subtype 0, ToDS and FromDS clear |
| 2 | 2 | duration | 0 |
| 4 | 6 | addr1 | DATA: the peer's node address. RECEIPT and trial copy: the group address |
| 10 | 6 | addr2 | the sender's node address |
| 16 | 6 | addr3 | the link address |
| 22 | 2 | sequence control | sent as 0. A chip may overwrite it; receivers ignore it |

addr1 alone decides the ACK: on the target chips a unicast addr1 always
solicits an ACK and a group addr1 never does (devourer
`src/RadiotapBuilder.h`). The chip appends the 4-byte FCS.

## 3. Link header

12 bytes, directly after the 802.11 header, on every frame.

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | magic | `4E` |
| 1 | 1 | version and type | high nibble: version, 1. Low nibble: type, 0 = DATA, 1 = RECEIPT |
| 2 | 1 | flags | bit 0: stream, 0 = control, 1 = video. Bit 1: trial copy. DATA only. Other bits are sent as 0 and ignored on receipt |
| 3 | 1 | reserved | sent as 0, ignored on receipt |
| 4 | 4 | epoch | the sender's epoch: random, never 0, drawn once at process start and never changed |
| 8 | 4 | counter | DATA: the frame counter. RECEIPT: the receipt's own sequence number |

- The frame counter starts at 1 and goes up by one for every DATA frame, in
  the order frames are handed to the radio, across both streams. A trial
  copy carries the counter of the frame it copies and does not advance it.
- The receipt sequence starts at 1 and goes up by one per receipt.
- Neither wraps. A process whose frame counter would wrap exits and is
  restarted, which draws a new epoch. That is 69 days at 714 frames a
  second.

## 4. DATA

The payload is one datagram, opaque, 1 to 1420 bytes. Its length is the MPDU
length minus the two headers; no length field is carried. An empty datagram
is not sent.

The largest MPDU is 24 + 12 + 1420 + 4 = 1460 bytes.

A trial copy is a DATA frame with the trial flag set and addr1 = the group
address. It is handed to the radio directly after the frame it copies, so it
never arrives ahead of it.

## 5. RECEIPT

A fixed 24-byte payload. The receipt's own epoch is the one in its link
header. On the air it is 64 bytes with the FCS.

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 4 | peer_epoch | the epoch currently held for the peer, adopted from any of its frames. 0 if none is held |
| 4 | 4 | highest | highest DATA frame counter delivered in that epoch. 0 if none |
| 8 | 4 | unique | DATA frames delivered in that epoch |
| 12 | 4 | retried | of those, how many were delivered from a copy with the 802.11 Retry bit set |
| 16 | 4 | trials | trial copies received in that epoch, delivered or not |
| 20 | 1 | heard_ago | receipt intervals since this end last heard the peer. 0 = within the current interval; saturates at 255; 255 whenever no peer epoch is held |
| 21 | 3 | reserved | sent as 0, ignored on receipt |

- "Delivered" means a DATA frame that passed the counter test in section 7,
  step 6. "Heard" means any frame that passed steps 1 to 4, so duplicates,
  trial copies and receipts all count.
- The four counters are cumulative within `peer_epoch` and restart at 0
  when it changes.

## 6. Rates and power

All frames: HT, one stream, 20 MHz, BCC, long GI, at the one power level
set at bring-up. Power is not carried in any frame.

| Frame | Rate |
|---|---|
| DATA, video stream | the rate the loop has chosen: MCS2, 3, 4 or 5 |
| DATA, control stream | MCS2 |
| RECEIPT | MCS2 |
| trial copy | one step above the rate in use |

## 7. Receiver rules

State held for the peer: its epoch (none at start), `highest`, `unique`,
`retried`, `trials`, the last receipt sequence accepted, and the time it was
last heard.

For each received frame, in order:

1. Drop unless the FCS is good; the frame is Data, subtype 0, with ToDS and
   FromDS clear; it is at least 36 bytes without the FCS; addr3 is the link
   address; addr2 is the peer's node address; and addr1 is this node's
   address or the group address.
2. Drop unless the magic is `4E` and the version is 1. Count the drop.
3. Drop if the epoch is 0; if the type is neither DATA nor RECEIPT; if a
   RECEIPT's payload is not exactly 24 bytes; or if a DATA payload is not 1
   to 1420 bytes.
4. If the epoch differs from the one held for the peer, or none is held:
   adopt it; set `highest`, `unique`, `retried`, `trials` and the last
   receipt sequence to 0; and tell the sender side the peer has restarted
   (section 8).
5. Note that the peer was heard.
6. DATA:
   - if the trial flag is set, add one to `trials`;
   - if the counter is above `highest`: set `highest` to it, add one to
     `unique`, add one to `retried` if the 802.11 Retry bit (frame control
     byte 1, bit 3) is set, and deliver the payload to the socket of its
     stream;
   - otherwise drop it. It is a duplicate.
7. RECEIPT: drop unless its sequence number is above the last one accepted;
   otherwise record that sequence and hand the receipt to the sender side.

Every 25 ms (the receipt interval) the receiver sends one RECEIPT with its
current values, whether or not anything arrived.

## 8. Sender arithmetic

State held: the frame counter; a write-off mark `W`, 0 at start; a baseline
(the counters of the last receipt judged, and this end's own counter when it
arrived); and the open trial batch, if any.

From every accepted receipt, whatever its `peer_epoch`:

- **The peer hears this end** if `heard_ago` is 40 or less (1 s).

The four counters are read only when `peer_epoch` is this end's own epoch.

- **Baseline.** Only differences between receipts are used. The first
  receipt after a start, a link-up, a peer restart or a rate change sets
  the baseline and is not judged. After a rate change, that is the first
  receipt whose `highest` has passed the counter at which the rate changed.
- **Per interval:** delivered = the rise in `unique`; lost = the rise in
  `highest` minus the rise in `unique`, counted from max(previous
  `highest`, `W`); retry share = the rise in `retried` over delivered.
- **Tail loss:** frames with a counter above `highest` that were handed
  over before the receipt four back arrived (about 100 ms) count as lost.
  A younger frame may only be queued behind a long retry chain. Each frame is
  counted lost once: when `highest` later passes it, it is not counted
  again.
- **In flight** = this end's counter - max(`highest` of the last accepted
  receipt, `W`), checked before every DATA handover. A frame is handed over
  only while fewer than 32 are in flight. With no receipts arriving (a
  fade), handover stops after 32 frames, so the chip never holds more than
  that, whatever its own FIFO depth. Receipts are always sent.
- **The write-off mark** `W` is set to the current counter at link-up, when
  the peer restarts, and when an accepted receipt finds DATA handover
  stopped, says `heard_ago` 0, and shows the same `highest` as the receipt
  before it: the peer hears this end and nothing more arrived, so the
  frames above `highest` spent their retry chains in a fade. Handover then
  resumes. While `highest` still rises (a long chain, a deaf ACK) nothing
  is written off.
- **Trials,** one batch at a time. A batch opens when a receipt is accepted,
  none is open, and none opened in the last 100 ms: each of the next 8
  video frames handed over gets a copy. It closes at the first receipt whose `highest` is above the counter
  of its last copy; arrived = `trials` then, minus `trials` at the opening
  receipt. A rate change or a trouble event discards the open batch and the
  history.

The statistics cover both streams. Control is a small share and always at
the floor rate.

## 9. The capacity statement

Not on the air: a 16-byte datagram on the local statement socket, every
100 ms (every fourth receipt interval).

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 2 | magic | `57 4E` |
| 2 | 1 | version | 1 |
| 3 | 1 | link | 0 = down, 1 = up |
| 4 | 4 | capacity_kbps | video capacity in kbit/s: 8000 (the cap) while the link is up, 0 while it is down |
| 8 | 4 | queue_ms | age in ms of the oldest datagram in the video queue |
| 12 | 4 | expired | video datagrams dropped at their deadline (or flushed at link-down) since start |

## 10. Examples

For codec tests. `link_id` 0x1234.

A video DATA frame from role 0, epoch 0xA1B2C3D4, counter 7, before the
payload:

```
08 00 00 00  02 57 4E 12 34 01  02 57 4E 12 34 00  02 57 4E 12 34 FF  00 00
4E 10 01 00  D4 C3 B2 A1  07 00 00 00
```

The receipt role 1 sends back, with its own epoch 0x01020304 and receipt
sequence 3, after delivering 6 of those 7 frames, one of them from a retry
copy, no trials, peer heard in the current interval:

```
08 00 00 00  03 57 4E 12 34 FF  02 57 4E 12 34 01  02 57 4E 12 34 FF  00 00
4E 11 00 00  04 03 02 01  03 00 00 00
D4 C3 B2 A1  07 00 00 00  06 00 00 00  01 00 00 00  00 00 00 00  00 00 00 00
```

A capacity statement for a link that is up at 8000 kbit/s with a 3 ms queue
and 12 datagrams expired:

```
57 4E 01 01  40 1F 00 00  03 00 00 00  0C 00 00 00
```

## 11. Not in version 1

No authentication tag, no encryption, no fragmentation, no capability
exchange. Any of them is a new version number, not a flag: a receiver drops
a version it does not know.
