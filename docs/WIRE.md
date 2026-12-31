# waybeam-now wire format, version 3

The byte-level companion to `docs/ARCHITECTURE.md`, which says why. This says
what goes on the air and on the local statement and report sockets, and the state each
end keeps to produce and read it. All multi-byte fields are little-endian.
Codec and receiver/sender rules: `include/now/`, tested against section 10.
On the radio: see `docs/BENCH.md`.

Amended 2026-11-20 by operator ruling, before any deployment, for outage
handling: the receipt interval is 25 ms (was 100). No byte changed.

Amended again 2026-11-20 by the redesign (ARCHITECTURE D6, D20): video goes
at one fixed rate; there are no trial copies; the receipt is a liveness and
statistics beacon; the in-flight bound, write-off and tail-loss rules are
removed (section 8). No byte changed. The trial flag and the receipt's
`trials` field are reserved: sent as 0, and ignored when read.

Version 2, 2026-11-21 (ARCHITECTURE D27, operator): a DATA payload may be up
to 3800 bytes (was 1420). That is the only change; the version nibble is 2,
so a version 1 receiver drops every frame and both ends update together.

Version 3, 2026-11-22 (ARCHITECTURE D28, D29, operator): control DATA
carries an 8-byte tag under a pre-shared key, keyed to the receiver's
control nonce, which each end announces in its receipts (the reserved
`trials` field). Video and receipts are unchanged and untagged. A version 2
receiver drops every frame.

Same version, 2026-11-22 (D32): flag bit 3 marks a control frame from the
ground's RC slot, on its own counter, aired once to the group address at
one MCS below the floor (sections 3, 6, 7, 8). Flag bit 2 marks the link's
one command, the synced jump (section 4). Until this version is frozen both
ends always run the same build.

Same version, 2026-11-22 (D34, operator): the receipt's last 3 bytes, reserved
until now, carry a key check: who holds the same PSK can tell from any
receipt, without transmitting (section 5). 0 there means "not sent", so a
receiver of an older build's receipts knows it cannot tell.

Same version, 2026-11-23 (D36): a camera also sends a link report on a local
socket (section 12). No air byte changed.

Same version, 2026-11-26 (D39, operator): the link header's reserved byte
carries the sender's throughput mode (section 3), and the link has a second
command, `MODE` (section 4). The statement's capacity is the mode's cap
(section 9). A build before this sends 0 there, the 8 Mbit/s mode, and
ignores the command.

Same version, 2026-12-23 (D51): two more commands, `SET` and `SETTINGS`
(section 4). A build before this ignores them at either end.

Same version, 2026-11-28 (D44, operator): a third mode, 2, the range mode,
with rates of its own (section 6); a ground's rates follow the mode in its
camera's link headers. The statement states the cap while the link is down
too (section 9). A build before this ignores a MODE of 2 and shows no cap
for it.

Same version, 2026-12-07 (D46, operator): a fourth mode, 3, auto, whose
video rate is the camera's current rung (section 6), and statement version
2, which adds the mode (section 9). An auto camera's DATA frames carry its
rung in flags bits 4–6 and its probe in bit 7 (section 3), which earlier
builds send as 0 and ignore. A build before this ignores a MODE of 3, and a ground of one sends
at mode 0's rates to an auto camera (section 3).

Same version, 2026-12-15 (D46 amended, operator): a fifth mode, 4, AUTO 60:
auto at 60 fps on all five rungs, blind video at MCS1 (section 6). Until
that evening it was AUTO 100, auto at 100 fps, at first on rungs 2 to 5
with blind video at MCS2; no build of that name was released. Mode 3
is AUTO 50. A camera with no stored mode starts in mode 3. A build before
this ignores a MODE of 4, and a ground of one sends at mode 0's rates to an
AUTO 60 camera (section 3): receipts at MCS2, so ship both ends together.

Same version, 2026-12-23 (D52): a
ground's RECEIPT says how strongly it hears the camera, `heard_dbm`, in the
link header's flags byte (section 5), which earlier builds send as 0 and
ignore. A camera in auto TX power with an earlier ground stays at its limit.

Same version, 2026-12-30 (operator): the receiver goes back to its peer's
counters after a forged frame far ahead (section 7, step 8). No byte changed,
and an end with this rule works with one without it.

Same version, 2026-12-31 (D53, operator): a camera's video is LDPC-coded, so
a ground must be able to receive that (section 6). No byte changed.

Same version, 2026-12-31 (D54, operator): a sixth
mode, 5, 1500 kbit/s on a 10 MHz channel, and MODE carries `ms_left` as JUMP does
(section 4), so it is 4 bytes, not 2. Both ends must run this build: one before it
ignores the longer MODE.

## 1. Addresses

Both ends are configured with the same 16-bit `link_id` and with different
roles, 0 and 1. Every address is derived from those; the adapter's factory
MAC is never used. The camera draws its `link_id` once and keeps it; a ground
learns it by scanning, from the camera's receipts: group-addressed from node
address role 0, with addr3 the link address (ARCHITECTURE D30, D31).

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
| 4 | 6 | addr1 | DATA: the peer's node address while the link is up, the group address while it is down (ARCHITECTURE D23). RECEIPT and trial copy: the group address |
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
| 1 | 1 | version and type | high nibble: version, 3. Low nibble: type, 0 = DATA, 1 = RECEIPT |
| 2 | 1 | flags | bit 0: stream, 0 = control, 1 = video. Bit 1: trial copy (reserved since 2026-11-20: sent as 0). Bit 2: the link command (section 4), on a control frame only. Bit 3: RC slot, on a control frame only (section 8). Bits 4–6: on a camera's DATA frame in auto (D46), its rung plus one, 1 to 5; 0 otherwise. Bit 7: on such a frame, the camera probes the next rung's MCS (D46). A ground shows them and its rates do not follow them. All of these on DATA only; other bits are sent as 0 and ignored on receipt. On a RECEIPT the byte is `heard_dbm` (section 5) |
| 3 | 1 | mode | the sender's throughput mode (ARCHITECTURE D39, D44): 0 = 8 Mbit/s, 1 = 12 Mbit/s, 2 = 4 Mbit/s range, 3 = auto (AUTO 50, D46), 4 = AUTO 60 (D46), 5 = 1500 kbit/s on a 10 MHz channel (ARCHITECTURE §3). A camera's is the link's; a ground has none and sends 0. A ground sends at the rates of the mode in its camera's last header (section 6; for a value it does not know, those of the mode it had, or is changing to); on a video frame or a receipt it is under no tag (D28). Other values are reserved |
| 4 | 4 | epoch | the sender's epoch: random, never 0, drawn once at process start and never changed |
| 8 | 4 | counter | DATA: the frame counter. RECEIPT: the receipt's own sequence number |

- The frame counter starts at 1 and goes up by one for every DATA frame, in
  the order frames are handed to the radio, across both streams. A trial
  copy carries the counter of the frame it copies and does not advance it.
- An RC-slot frame (flag bit 3) carries the RC counter instead: its own
  sequence, starting at 1 and going up by one per RC frame, so the frame
  counter, which receipts count, never has gaps from frames that are never
  acknowledged.
- The receipt sequence starts at 1 and goes up by one per receipt.
- Neither wraps. A process whose frame counter would wrap exits and is
  restarted, which draws a new epoch. That is 69 days at 714 frames a
  second.

## 4. DATA

A video payload is one datagram, opaque, 1 to 3800 bytes. A control payload
is one datagram of 1 to 3792 bytes followed by its 8-byte tag. The length
is the MPDU length minus the two headers; no length field is carried. An
empty datagram is not sent.

**The control tag** (ARCHITECTURE D29) is SipHash-2-4 under the 128-bit PSK,
written little-endian after the datagram, over:

```
receiver's control nonce (4 bytes, LE) || addr1 || addr2 || addr3 || link header || datagram
```

That is every MPDU byte except frame control, duration and sequence control
(the chip may set the Retry bit and write the sequence), with the nonce
in front. The nonce is not carried in the frame: the sender takes it from
the peer's last receipt (section 5), the receiver supplies its own.

The largest MPDU is 24 + 12 + 3800 + 4 = 3840 bytes, for video and for
control alike (3792 + 8). The 3800 is the
operator's ceiling (D27): devourer's MT7612U RX MAC silently drops an MPDU
over 3836 bytes without the FCS, and 24 + 12 + 3800 = 3836. The Realtek chips
take about 3992.

**A link command** (ARCHITECTURE D32, D39) is a control frame, tagged and
replay-checked like any other, with flag bit 2 set. Its payload is never
delivered to the control output. There are four: `JUMP`, `MODE` and `SET` from
the ground, `SETTINGS` from the camera. An end sends one at a time, and a new
one replaces the one still repeating.

`JUMP`:

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | command | 0x01 = JUMP |
| 1 | 1 | channel | the 5 GHz 20 MHz channel both ends move to |
| 2 | 2 | ms_left | milliseconds until both ends retune, LE; stamped when the frame is handed to the radio, not when queued |

The ground sends it on the control counter, at the floor rate, every 50 ms
from the user's request until 500 ms later, counting down, ahead of all other
traffic; the camera does not answer. A receiver keeps the earliest deadline
any copy implies (capture time plus `ms_left`), since a delayed copy only
ever implies a later one. One with `ms_left` over 500 is ignored. The width of the
channel stays as it is.

`MODE`:

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | command | 0x02 = MODE |
| 1 | 1 | mode | the throughput mode the camera is to use, as in the link header (section 3) |
| 2 | 2 | ms_left | milliseconds until both ends change the channel's width, LE, stamped as a JUMP's; it counts only to a mode of the other width, and a command to one with more than 500 is ignored |

The ground sends it like a JUMP, every 50 ms for 500 ms. To a mode of the same
width nothing is synced: the camera takes the first copy, uses the mode from its
next frame on, and keeps it in its state directory; the later copies change
nothing. To mode 5 from any other, and back, both ends retune at the deadline,
as for a JUMP, to the same channel at the other width, and the camera is in the
new mode from there; both go back unless the link holds (ARCHITECTURE §3). It does
not answer: the mode byte of its link headers tells the ground.

`SET` (D51):

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | command | 0x03 = SET |
| 1 | 1 | request | 1 to 255, a new one for each request; the camera takes a request once per ground epoch and number |
| 2 | 3 to 62 | text | one `name=value` |

The ground sends it like a MODE, every 50 ms for 500 ms. No command says
when it was sent (`ms_left` counts from when a copy is heard): one jammed and
recorded in all its copies can be released later, one copy after another,
until another control frame or command has passed.

`SETTINGS` (D51):

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | command | 0x04 = SETTINGS |
| 1 | 3 to 240 | text | `name=value` pairs, one space between two, no name twice |

The camera sends it while its link is up and keyed: when the text changes and
every 2 s, each time every 50 ms for 150 ms. A name is of `a-z 0-9 _`, a value
of `A-Z a-z 0-9 _ . -`; a text of any other form is ignored. The names are not
the link's (ARCHITECTURE §14).

Any other command value, or a length other than its command's, is ignored.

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
| 16 | 4 | ctl_nonce | this end's control nonce (D29): 0 if it holds no PSK; otherwise random, never 0, drawn at start and moved each time it takes control from a new sender epoch (section 7, step 6) |
| 20 | 1 | heard_ago | receipt intervals since this end last heard the peer. 0 = within the current interval; saturates at 255; 255 whenever no peer epoch is held, and until the ACKing adapter first hears the peer (a receive-only ear alone never counts, ARCHITECTURE D35) |
| 21 | 3 | key_check | D34: 0 if this end holds no PSK; otherwise the low 24 bits of SipHash-2-4 under the PSK over `ctl_nonce` alone (4 bytes, LE), and 1 where those are 0. No control tag's message is 4 bytes long. A receiver holding a PSK compares it with its own computation over the same nonce: equal is the same key, different is another key, 0 is a sender that does not say |

- **`heard_dbm`** (D52, 2026-12-23) is not in the payload but in the
  link header's `flags`, which earlier builds send as 0 and ignore: how
  strongly a ground's ACKing adapter heard the peer's frames since its last
  receipt, the mean RSSI in dBm, negated: 1 to 127. 0 is "not said": nothing
  heard, a camera's receipt, or an earlier build. Like the whole receipt it
  is not authenticated (D29).
- "Delivered" means a DATA frame that passed the counter test in section 7,
  step 6. "Heard" means any frame that passed steps 1 to 4, so duplicates,
  trial copies and receipts all count.
- The four counters are cumulative within `peer_epoch` and restart at 0
  when it changes.

## 6. Rates and power

All frames: HT, one stream, 20 MHz (10 MHz in mode 5), BCC (a camera's video of 300 bytes and up
without the FCS: LDPC, ARCHITECTURE D53), long GI, all at one power
level at a time (ARCHITECTURE D19, D43, D51); STBC when the sender has two TX chains (ARCHITECTURE D26). Power is not carried in any frame.

| Frame | Rate |
|---|---|
| DATA, video stream | the mode's video rate (ARCHITECTURE D45): MCS4 in the 8 and 12 Mbit/s modes, MCS1 in the range mode (D44), the current rung's in auto (D46: MCS1 to MCS5 in both autos, set by the camera's rule; while it probes, the next rung's); the mode's video floor while the link is down (blind, D23): MCS2, MCS3 (D39), MCS1, MCS1, MCS1; MCS0 throughout in the 10 MHz mode |
| DATA, control stream | the mode's floor (with its tag): MCS2; MCS1 in the range mode and in both autos; MCS0 in the 10 MHz mode |
| DATA, RC slot | one below the floor (D32): MCS1; MCS0 in the range mode, in both autos and in the 10 MHz mode, where everything is. Always to the group address, with its tag |
| RECEIPT | the mode's floor: MCS2; MCS1 in the range mode and in both autos; MCS0 in the 10 MHz mode |

The mode is the camera's own on a camera, and on a ground the one in its
camera's last link header (section 3), or, just retuned to or from mode 5 and not heard
yet, the one it retuned to.

## 7. Receiver rules

State held for the peer: its epoch (none at start), `highest`, `unique`,
`retried`, the last receipt sequence accepted, and the time it was last
heard. With a PSK, also the control state: this end's control nonce, the
sender epoch control is taken from (none at start), and the highest control
counter. Only a control frame whose tag verified changes the control state.

For each received frame, in order:

1. Drop unless the FCS is good; the frame is Data, subtype 0, with ToDS and
   FromDS clear; it is at least 36 bytes without the FCS; addr3 is the link
   address; addr2 is the peer's node address; and addr1 is this node's
   address or the group address.
2. Drop unless the magic is `4E` and the version is 3. Count the drop.
3. Drop if the epoch is 0; if the type is neither DATA nor RECEIPT; if a
   RECEIPT's payload is not exactly 24 bytes; if a video payload is not 1
   to 3800 bytes; or if a control payload is not 9 to 3800 bytes.
4. If the epoch differs from the one held for the peer, or none is held:
   adopt it; set `highest`, `unique`, `retried` and the last receipt
   sequence to 0; and tell the sender side the peer has restarted
   (section 8). The control state is not touched.
5. Note that the peer was heard. A DATA frame whose addr1 is the group
   address, the RC slot aside, says the peer sends blind (ARCHITECTURE D23);
   a ground reports it.
6. Video DATA:
   - if the counter is above `highest`: set `highest` to it, add one to
     `unique`, add one to `retried` if the 802.11 Retry bit (frame control
     byte 1, bit 3) is set, and deliver the payload to the video socket;
   - otherwise drop it. It is a duplicate. Exception, a ground with an
     ear (D35): a counter below `highest` that neither adapter has heard
     (within the last 64 counters) is delivered at once and adds one to
     `unique`; `highest` stays.
   - With an ear, `retried` counts the acknowledging adapter's copies
     only: one is added when that adapter's first copy of a counter (within
     the last 64) has the Retry bit set, whichever adapter delivered it. A
     ground without an ear counts the same, so the camera's retry share
     (D46) does not fall when an ear hears a first airing the acknowledging
     adapter missed.

   Control DATA:
   - drop it if this end holds no PSK, or if the tag does not verify
     against this end's current nonce. Count either;
   - if a control sender epoch is held and the frame's epoch differs (the
     peer restarted, or a recording from before it did): drop it, move this
     end's nonce, hold the frame's epoch, and set the highest control
     counter to 0. The next nonce is the low 32 bits of SipHash-2-4 under
     the PSK over (current nonce LE || frame's epoch LE), 1 if that is 0, so
     it cannot be predicted without the key: receipts are untagged, and a
     predictable nonce could be announced in a forged receipt to harvest
     frames for a later replay. Nothing tagged under the old nonce
     verifies again; the peer learns the new nonce from the next receipt.
     The link epoch does not change, so the peer sees no restart;
   - otherwise hold the frame's epoch; drop the frame as a duplicate unless
     its counter is above the highest control counter; set that counter to
     it; update `highest`, `unique` and `retried` as for video, if the
     counter is above `highest`; and deliver the datagram, without its tag,
     to the control socket (or the tunnel).

   RC DATA (control with flag bit 3) follows the control rules above, with
   these differences: the duplicate test uses its own highest RC counter
   (set to 0 with the control counter at a nonce move), it never changes
   `highest`, `unique` or `retried`, and a counter that skips ahead counts
   the skipped values as RC lost, except on the first RC frame after a
   start or a nonce move.
7. RECEIPT: drop unless its sequence number is above the last one accepted;
   otherwise record that sequence and hand the receipt to the sender side.
8. Resync. Video and receipts are untagged, so anyone can send one frame that
   puts `highest`, or the receipt sequence, far ahead; without this step every
   real frame after it would be dropped until a restart.
   - A frame follows when its counter is 1 to 64 above the one before it from
     the same adapter; one equal to it is a resend and changes nothing; any
     other starts a new run at itself.
   - DATA (RC aside), at step 6: when the last 32 frames of a run, its first
     one counted, were each at least 64 below `highest` as they came, set
     `highest` to one less than the last one's counter, lower `unique` to
     at most `highest` and `retried` to at most `unique`, and treat that last
     frame as new.
   - RECEIPT, at step 7: the same with the last 8 of a run, each at least 32
     below the last sequence accepted; take the last one.
   - Nearer than that, the peer catches up by itself.
   - With an ear, each adapter has its own run and either can end the wait,
     but not while the other one's run (8 frames, or 2 receipts, or longer) is
     within 64 (32) of the top and has been heard within this one's last 1024
     frames (64 receipts): then the top is real and this adapter lags.
   - A peer that sees a `highest` it has not reached rejects every receipt
     until the resync, and the first one after it is its new baseline
     (section 8). One it had reached: it rejects the one receipt in which
     `highest` goes down. Control and RC have their own counters, which only a
     verified frame moves, and need no such step.

Every 25 ms (the receipt interval) the receiver sends one RECEIPT with its
current values, whether or not anything arrived.

## 8. Sender rules

State held: the frame counter, and the last receipt accepted.

From every accepted receipt, whatever its `peer_epoch`:

- **The peer hears this end** if `heard_ago` is 40 or less (1 s). Link up
  and down follow from that (ARCHITECTURE §5.5). From down, the receipt must
  say `heard_ago` 1 or less.

The counters are read only when `peer_epoch` is this end's own epoch, and
only for statistics. Between two accepted receipts, delivered is the rise in
`unique`; lost is the rise in `highest` minus the rise in `unique`, counted
from max(previous `highest`, this end's counter at the last link-up or peer
restart), since a fresh receiver's `highest` starts at the first frame it
hears; retry share is the rise in `retried` over delivered. The first
receipt after a start, a link-up or a peer restart sets the baseline and is
not counted.

A receipt about this end's epoch whose counters cannot be true is not used
for statistics, and is counted: `highest` above
this end's own counter, `unique` above `highest`, `retried` above `unique`,
or, against the baseline, any of the three lower. Within one peer epoch
they only rise; a peer restart is seen in its new epoch (§7.4) before its
first receipt is read. A rejection also drops the baseline, since the
baseline may be the receipt that was wrong: the next receipt sets it again.
It still counts for liveness: statistics never cost the link.

Nothing here gates DATA while the link is up. Receipts are always sent.

**Control** (D29) is sent only by an end that holds a PSK, and only while it
holds a non-zero control nonce for the peer: the `ctl_nonce` of the peer's
last accepted receipt. It is kept when the peer appears to restart (§7.4),
since an untagged frame can fake that: a really restarted peer rejects the
old nonce's tags until its next receipt brings the new one.
Until then control waits in its queue and expires at its deadline. It waits
the same way while the peer's last receipt carries a key check (§5, D34)
that says another key: the peer would only drop it. The tag
is computed when the frame is handed to the radio, with the nonce held
then, so a nonce change never leaves a backlog tagged under the old one.

**The RC stream** (D32, ground only) holds one datagram: a newer one replaces
it. It goes ahead of control and video (a due receipt still goes first), at most every 4 ms, and is dropped after
20 ms unsent. Its frame goes to the group address, so it is aired once and
never retried behind a newer one, at MCS1, with flag bit 3, the RC counter
and the control tag. It needs the peer's nonce, and no other key's check, like any control.

## 9. The capacity statement

Not on the air: a 17-byte datagram on the local statement sockets
(`--statement-out`; a camera's always include the abstract `@now-stmt`,
ARCHITECTURE D40), every 100 ms (every fourth receipt interval). Its reader
in plain C is `include/now/statement.h`.

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 2 | magic | `57 4E` |
| 2 | 1 | version | 2 (D46; version 1, 16 bytes without `mode`, is still read) |
| 3 | 1 | link | 0 = down, 1 = up |
| 4 | 4 | capacity_kbps | video capacity in kbit/s: the mode's cap (8000, 12000, 4000 or 1500, D39, D44), in auto its current rung's (4000, 6000, 8000, 12000 or 18000, D46), whether the link is up or down (before D44: 0 while down) |
| 8 | 4 | queue_ms | age in ms of the oldest datagram in the video queue |
| 12 | 4 | expired | video datagrams dropped at their deadline since start |
| 16 | 1 | mode | the sender's throughput mode, as in the link header (section 3) |

A version 1 reader (a `wbn_venc` before D46) drops every version 2
statement, in any mode, and leaves venc alone: `now_link` and `wbn_venc`
ship together in the camera bundle.

## 10. Examples

For codec tests. `link_id` 0x1234.

A video DATA frame from role 0, epoch 0xA1B2C3D4, counter 7, before the
payload:

```
08 00 00 00  02 57 4E 12 34 01  02 57 4E 12 34 00  02 57 4E 12 34 FF  00 00
4E 30 01 00  D4 C3 B2 A1  07 00 00 00
```

The receipt role 1 sends back, with its own epoch 0x01020304 and receipt
sequence 3, after delivering 6 of those 7 frames, one of them from a retry
copy, control nonce 0x11223344, peer heard in the current interval, under the
PSK `00 01 02 … 0F` (key check 0x4D7A2B):

```
08 00 00 00  03 57 4E 12 34 FF  02 57 4E 12 34 01  02 57 4E 12 34 FF  00 00
4E 31 00 00  04 03 02 01  03 00 00 00
D4 C3 B2 A1  07 00 00 00  06 00 00 00  01 00 00 00  44 33 22 11  00 2B 7A 4D
```

A control DATA frame from role 1 to role 0, epoch 0x01020304, counter 9,
datagram `52 43`, tagged under the PSK `00 01 02 … 0F` for role 0's control
nonce 0x11223344 (the tag is the last 8 bytes):

```
08 00 00 00  02 57 4E 12 34 00  02 57 4E 12 34 01  02 57 4E 12 34 FF  00 00
4E 30 00 00  04 03 02 01  09 00 00 00  52 43
5B 82 B1 73 57 AB EF F3
```

The ground's first RC-slot frame under the same PSK and nonce: role 1, epoch
0x01020304, RC counter 1, datagram `C8 18 16 00`, to the group address:

```
08 00 00 00  03 57 4E 12 34 FF  02 57 4E 12 34 01  02 57 4E 12 34 FF  00 00
4E 30 08 00  04 03 02 01  01 00 00 00  C8 18 16 00
CC 1C 59 F7 EA 0B C8 9A
```

A capacity statement for a link that is up at 8000 kbit/s with a 3 ms queue
and 12 datagrams expired:

```
57 4E 01 01  40 1F 00 00  03 00 00 00  0C 00 00 00
```

## 11. Not in version 3

No encryption, no tag on video or receipts (D28), no fragmentation, no
capability exchange. Any of them is a new version number, not a flag: a
receiver drops a version it does not know.

## 12. The link report

Not on the air: a camera's `now_link` sends 7 bytes to `127.0.0.1:14654`
once a second, after its per-second health verdict (D25), for `wbn_rc`'s OSD
(D36). A ground sends none. Codec: `include/now/report.h`.

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 2 | magic | `57 52` |
| 2 | 1 | version | 1 |
| 3 | 1 | rssi_dbm | int8: the second's mean RSSI of the frames heard from the peer; 0 = none heard |
| 4 | 1 | channel | the home channel |
| 5 | 2 | reasons | the verdict's reason bits (`include/now/health.h`): 0 good; bit 0 down; any other bit degraded |

A reader takes 7 bytes or more and ignores the rest, so a later field needs
no new version; it ignores reason bits it does not know. Example: -38 dBm,
channel 44, retries and host drops: `57 52 01 DA 2C 14 00`.
