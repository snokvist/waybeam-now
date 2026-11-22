# Proposal: open video, a PSK-locked control link and tunnel, camera identity, user scan, synced jump

Status: **proposed, rulings collected, awaiting a final review verdict**
(2026-11-22). The operator's rulings are listed at the end. Nothing here is
in `ARCHITECTURE.md` or `WIRE.md` yet. In the implementation PR the rows
move into the D-table, the wire change becomes WIRE version 3 in the same
commit, and this file is deleted.

## The model

An HDZero-like video link:

- **The camera works on its own.** It boots on its stored channel with an
  identity of its own and sends video. Nothing has to be paired before a
  ground can watch it.
- **A ground finds a camera by scanning, when the user asks.** It lists what
  it hears; the user picks one. The ground never moves by itself.
- **Video is open.** Any ground that picks the camera sees it.
- **The control link only works with a matching PSK on both ends.** It is an
  IP tunnel inside `now_link`, carrying remote control, telemetry and
  anything IP. Without the key, video still works and control does not.
- **One command:** the ground can move both ends to another channel with a
  synced jump, which reverts by itself if the link does not come up there.

Constraints: lean, no encryption, and none of waybeam-link's
command-and-control (claim, CSA negotiation, quickconnect, scout).

## Why

- **The link id collides today.** Every unit ships with link id `5742`, so
  two cameras on one channel share addresses. Seen on 2026-11-21: .232
  booted onto the CV610's link and channel (`BENCH.md`, the 8733BU live run).
- **Finding a camera means editing config.** On 2026-11-22 channel 36 went
  bad, and recovering took a config edit on the camera and a restart of the
  ground with a new `--channel`.
- **The control stream is unauthenticated** (`ARCHITECTURE.md` §9). Remote
  control over it needs a key before flight.

## Rows

| Row | Rule |
|---|---|
| D28 | **Video is open.** Video DATA and RECEIPTs carry no tag. Any ground configured with (or that has picked) a camera's channel and link id receives its video, as with HDZero. A ground that ACKs is still that camera's one peer (1:1, D1). |
| D29 | **Control needs the PSK at both ends.** Each end may hold one 128-bit pre-shared key. Every control DATA frame ends in an 8-byte SipHash-2-4 tag over the peer's **control nonce** (a 32-bit value each end draws and announces in its receipts), addr1, addr2, addr3, the link header and the payload. A receiver accepts a control frame only when the tag verifies against its own current nonce. Replay rules below. An end without a PSK neither sends nor accepts control, and has no tunnel. A failed tag is dropped and counted (`rx.bad_tag`); the health page shows `control: no key`, or `control: key mismatch` after 1 s of failed tags and none verified while the link is up. Video is unaffected either way. |
| D30 | **The camera's link id is its own.** On first start the camera draws a random 16-bit id (`getrandom`) and keeps it in its state directory; it is stable from then on and differs between cameras. On a 1-in-65,536 collision the user changes one camera's id. (Random, not from the factory MAC: devourer reads the MAC only after bring-up, after the id is needed, and cheap boards may share one.) |
| D31 | **Scanning is a user action on the ground, from the health page.** A scan button makes the running `now_link` step through every 5 GHz 20 MHz channel (36–48, 52–64, 100–144, 149–165; 25), listening about 150 ms on each with its own TX muted, and list every camera heard: channel, link id, RSSI and the receipt's `heard_ago` (whether some ground is already linked). It hears the camera's group-addressed receipts, every 25 ms. The user picks one; the ground writes that channel and link id to its state directory and exits, and the service's restart loop starts it on the pick. The ground never scans or changes channel on its own. This amends §1 "not in scope: channel switching" for these user actions only. |
| D32 | **Control is an IP tunnel inside `now_link`; one link command, the synced jump.** With a PSK and `--tun`, `now_link` opens a TUN interface and every IP packet is one control datagram. RC and telemetry are plain UDP over it to the hub's existing CRSF/telemetry port, 14550. The ground's CRSF RC frames take a newest-wins RC slot aired once (below). `now_link` carries exactly one command of its own, the synced jump: no claim, no CSA negotiation, no other commands. (Amends D8 for the tunnel: it is in-process, not an adaptor.) |
| D33 | **Retry limit A/B with FEC.** D21's retry limit 16 is re-tested at 5–7 against 16, both ends, on each adapter (8812EU, 8812CU, 8733BU, 8812AU; MT7612U ground), with venc FEC on, judged on FEC failed blocks, control and tunnel loss, and RC delay. The operator rules on the numbers. |

## Wire changes (WIRE version 3)

- **Version nibble 3.** A version 2 receiver drops every frame, so both ends
  update together.
- **Control DATA only:** an 8-byte tag, little-endian, after the payload:
  `SipHash-2-4(PSK, peer_nonce || addr1 || addr2 || addr3 || link header ||
  payload)`. `peer_nonce` is the peer's control nonce, which the sender
  learned from the peer's receipts; it is not carried in the frame; the
  receiver supplies its own.
- **RECEIPT:** the reserved `trials` field (offset 16, WIRE §5) becomes
  `ctl_nonce`, this end's control nonce: 0 means "no PSK" (the health page
  shows "peer has no key"). With a PSK it is drawn like the epoch, random
  and never 0, at start and on every redraw.
- **The tag is computed when the frame is handed to the radio
  (`Link::next`), not when queued,** so a nonce change never leaves a
  backlog tagged with the old nonce.
- **Flags:** bit 2 (0x04) = link command (never delivered to the tunnel);
  bit 3 (0x08) = RC slot frame. Both are under the tag.
- **Counters:** the RC slot has its own counter sequence, so RC never
  leaves gaps in the unicast counter that receipts count (§8).
- **A control frame waits in the queue (200 ms deadline) until the sender
  holds the peer's nonce,** that is, until it has heard a receipt.
- **Ceilings:** video 3800 bytes, unchanged. Control 3792, so that
  24 + 12 + 3792 + 8 stays within the MT7612U's 3836 (D27); the reader
  enforces it for control, and a tagged payload is at least 9 bytes. The
  tunnel MTU (1400) sits well below it.
- **Receiver rules (WIRE §7, step 6):** a control frame is delivered only
  if its tag verifies and it passes the control replay rules; otherwise it
  is dropped and counted.
- **Examples (WIRE §10):** one new byte vector with a fixed PSK and epoch,
  one RC frame, and one with a bad tag.

## Control replay rules (D29)

The receiver keeps, beside the shared receipt counters, a control state:
the sender epoch it accepts control from, the highest control counter, and
the highest RC counter. Only frames whose tag verified change it; an
untagged (video) frame can never reset it.

- **No sender epoch held yet:** the first verified frame sets it.
- **A verified frame from a different sender epoch** (the peer restarted, or
  a recording from before its restart): not delivered. The receiver draws a
  **new control nonce** and holds the new sender epoch. Every frame
  recorded so far was tagged with the old nonce, so none verifies again. A
  real restarted peer learns the new nonce from the next receipt (25 ms).
- **Only the nonce changes, never the link epoch,** so the peer sees no
  restart: no `peer_restarted`, no reset of the receipt statistics, and no
  redraw on its side. (A redraw of the link epoch would look like a restart
  to the peer and, with control flowing both ways, set off an endless
  redraw loop; review 3, B1.)
- **Same sender epoch:** a control frame is delivered if its counter is
  above the highest control counter; an RC frame (flag bit 3, checked only
  after the tag verified, and before the shared `highest` test) if above
  the highest RC counter.
- **Statistics:** a verified unicast control frame also updates the shared
  counters (`highest`, `unique`) that receipts report, so control is never
  booked as video loss. RC frames are counted on their own (`rx.rc`), not
  in the receipt statistics.
- **Limit:** a forged receipt with a high sequence number flips the nonce
  the sender tags with, and makes later real receipts stale (WIRE §7.7),
  until the peer's epoch changes. Control fails closed; the same single
  frame already takes the link down today, so this adds no exposure.
- **Test:** both ends sending control; restart each end; the nonce redraws
  stop after one.

## Synced jump (D32)

A simplified 802.11 channel switch announcement (hostapd's CSA): the ground
announces "channel X in N ms", repeated with the remaining time, and both
ends switch at the same moment.

- **One state per end:** `Idle`, `Scan` (ground only), `Armed`, `Trial`. A
  scan, a pick or a jump starts only from `Idle`; the health page refuses
  otherwise. On the camera, a `JUMP` arms from `Idle`; in `Armed`, repeats
  for the same channel only tighten the deadline; anything else is ignored.
  The revert
  target is always the channel in the state directory, never an uncommitted
  one.
- **Command.** `JUMP` (flags bit 2) carries channel X and the milliseconds
  left, stamped when the frame is handed to the radio (`Link::next`), not
  when queued. The ground sends it every 50 ms for 500 ms, counting down.
  The camera arms on the first authentic `JUMP` and keeps the **earliest**
  deadline any repeat implies (a delayed frame only ever implies a later
  one). It does not answer.
- **Timing:** the main loop's receive wait (up to 20 ms) is clamped to the
  jump deadline. A retune longer than 2 s would trip the send watchdog
  (`kSendStuckUs`); retune time is a bench check.
- **Both ends at zero:** retune with `SetMonitorChannel`, which re-applies
  the TX power offset (to be confirmed in devourer before building;
  `FastRetune` does not).
- **Commit or revert, the same rule on both ends.** Commit X to the state
  directory only after a receipt captured **after** the retune (its capture
  time, `fr.t_us`, not when it is processed: up to 128 frames can be
  queued across the retune), with
  `heard_ago` ≤ 1, and the link up continuously for 2 s since. Otherwise, at
  10 s, go back to the stored channel and write nothing. (The link-up flag
  alone is not enough: it stays true for 1 s on receipts from the old
  channel.) A power cut before the commit boots on the old channel; the peer
  reverts within 10 s.
- **Failure costs at most about 10 s of video.**
- **Channels:** any 5 GHz 20 MHz channel, DFS included. devourer has no
  radar detection and no regulatory database; compliance is the operator's.
- **Recovery from a split** (one end committed, the other reverted, e.g. a
  crash at the 10 s edge, or a forged receipt on X, since receipts are
  untagged): a user scan finds the camera.

## Tunnel (D32)

- **In `now_link`**, enabled by `--tun` (requires `--psk`). It replaces the
  `--control-in`/`--control-out` sockets for that run; the two are mutually
  exclusive. Glue code, not core.
- `now_link` creates the interface itself (`TUNSETIFF`; BusyBox `ip` cannot)
  and sets it up: camera `10.5.0.1/30`, ground `10.5.0.2/30`, MTU 1400,
  IPv6 off. The camera's kernel has the TUN driver (`/proc/misc`, checked on
  .232).
- **MTU 1400:** one frame's full retry chain at MCS2 is about 15 ms, inside
  video's 20 ms host deadline; a 3792-byte frame's is about 30 ms and would
  expire video. Traffic from a 1500-byte LAN fragments, or the ground clamps
  the TCP MSS.
- **Rate cap: 500 kbit/s, 4 KiB burst** (token bucket), about 3–4 % of the
  air at MCS2. A packet over the cap is dropped and counted; TCP backs off.
  Control has strict priority over video (D13), so an uncapped copy would
  take video's airtime. Enough for SSH, MAVLink and a web UI, not bulk.
  UDP to port 14550 has **its own bucket, 200 kbit/s**, so a transfer never
  drops RC or telemetry, and a stream on 14550 cannot take video's airtime
  either. RC-slot frames are bounded by their own size and interval.
- **Threads:** the TUN fd joins the reader thread's poll set (the reader
  then starts whenever `--tun` is given); the buckets and classification
  run there, before the push under the state lock. The TUN write (non-
  blocking) is on the main thread, where control output goes today. Tag
  verification runs on the main thread, never in the RX callback. Retunes
  run on the main loop under the TX lock; the HTTP thread only posts a
  request.
- **RC slot** (ground end only): a packet to UDP port 14550 carrying a CRSF
  RC-channels frame (sync byte, type `0x16`) goes to one slot in `TxQueues`
  instead of the control FIFO. A newer one replaces the waiting one
  (counted). The slot is sent before everything else, with a 20 ms host
  deadline, at most every 4 ms, and only packets up to 128 bytes qualify.
  - **Aired once:** to the link's group address, as blind video while down
    (D23), so the chip sends it once and waits for no ACK. Tagged as control.
  - **Rate:** `kFloorMcs - 1`, today MCS1: about 100 µs per frame, under
    2 % of the air at 150 Hz, more range than video; it follows a future
    floor. Amends D16 for this slot only.
  - **Limit:** RC goes ground → camera, so it can wait in the ground's chip
    behind the ground's own unicast tunnel frames (one BE queue; devourer
    has no per-frame queue select). Worst on an MT7612U ground, which has no
    chip lifetime. Measured per ground chip in the bench check.
  - The camera delivers it to the tunnel like any control packet.

## Health (D25)

- Loss caused by design no longer reads "degraded": RC is counted apart,
  and with a lower retry limit raw loss is expected.
- Degraded on: link down, a receipt gap, host drops, any FEC failed block
  (ground), or raw loss above a share set from the D33 A/B.
- **The page shows control, tunnel and RC traffic** (operator, 2026-11-22),
  on both ends, in `/live` and `/health` and as two new charts beside
  Video, Loss and FEC:
  - **Status line:** `control: ok`, `no key`, `peer has no key` (peer nonce
    0) or `key mismatch`; tunnel up or down; failed tags per second.
  - **Tunnel chart:** kbit/s out and in, and packets dropped by each cap
    (bulk and port 14550) per second.
  - **RC chart:** on the ground, RC frames sent, replaced in the slot, and
    expired per second; on the camera, RC frames received, RC lost (gaps in
    the RC counter) and the longest gap between RC frames in the second, in
    ms. The gap is the RC freshness a pilot feels; one-way delay itself
    needs synced clocks and stays a bench measurement.
  - About 40 lines of glue; the counters exist anyway.

## Configuration and interface

- **State directory** (`--state DIR`, default `/etc/waybeam-now/state`) holds
  `channel` and `link_id`, one value each, written atomically (temporary
  file, fsync, rename). `now_link` reads them at start; `--channel` and
  `--link-id` are only the defaults when a file is absent. The boot script
  does not change and the shell-sourced `ARGS` line is never edited.
- **Camera:** `--psk FILE --tun`, optional. Without them, video only.
- **Ground:** the same, plus the health page's scan, pick and jump. A pick
  exits `now_link` so a restart applies it: the service script's loop does
  that; a ground run by hand must be restarted by hand.
- **PSK file:** 32 hex characters, readable by root only (`now_link` refuses
  a looser mode). Generate with `head -c 16 /dev/urandom | hexdump -e '16/1 "%02x"'`.
- **Health page actuators** (scan, pick, jump) on the ground only. No login:
  the page is on the ground's own LAN (operator ruling).
- **`--retry N`** for the D33 A/B, default 16 until ruled.

## Scan details (D31)

- The RX filter switches at runtime (atomic) from an exact addr3 match to
  the prefix `02 57 4E ?? ?? FF`; frames matched by prefix go to the scan
  list only, never through `Link::on_frame`; TX mute is a runtime flag (today `--mute`
  is fixed at start).
- Each dwell is an index and a deadline in the main loop, using
  `FastRetune` (RX only); the first ~10 ms of a dwell is ignored. The scan
  ends with `SetMonitorChannel` back to the stored channel.
- A camera linked to another ground is heard only through its receipts
  (`own_addr_only` drops its unicast video), so the list is built from
  receipts.
- Video stops for about 4–5 s; the button says so.

## Cost and what is reused

- **SipHash-2-4:** about 100 lines, copied from waybeam-p2p `src/auth.cpp`
  (same author; tested there against the reference vectors). No Monocypher.
- **CPU:** one hash per control frame; video is not hashed.
- **Core:** 1,038 lines today (`include/now` without `radio.h`). The
  operator allows up to 1,500 (§10 updated in the implementation PR).
- **Estimate (review 3, new/changed lines):**

  | Part | Core | Glue | Tests | Docs |
  |---|---|---|---|---|
  | D29 tag, SipHash, control state, nonce | 185 | 50 | 170 | – |
  | D30 id + state directory | 0 | 45 | 20 | – |
  | D31 scan + page UI | 10 | 290 | 40 | – |
  | D32 synced jump | 90 | 75 | 120 | – |
  | RC slot | 65 | 25 | 70 | – |
  | Tunnel in `now_link` | 0 | 170 | 50 | – |
  | WIRE v3 + ARCHITECTURE/WIRE/DISTRIBUTION | – | – | 30 | 260 |
  | Packaging | – | 15 | – | 20 |
  | D33 retry flag, health verdict | 30 | 15 | 25 | 40 |
  | **Total ≈ 2,005** | **380** | **685** | **525** | **320** |

  Core ≈ 1,420 against the 1,500 limit, if the tunnel, buckets and CRSF
  classifier stay in glue.

## Counterparts and limits

- **Anyone can watch the video,** by design (D28).
- **Anyone can jam, and can read control.** No encryption, by ruling.
- **A second ground that picks the same camera and ACKs** shares the peer
  address with the first; the link misbehaves for both (D1). The scan's
  `heard_ago` shows that a camera already has a ground.
- **The ACK responder answers any frame to its address,** so a forger can
  make the camera believe a video frame landed. Receipts are the liveness
  truth; only control is unforgeable.
- **A forged frame can flip the peer epoch the sender tags with** until the
  next real frame (§7.4): equivalent to jamming.
- **The health page has no login** (ruling).
- **The retry limit is session-wide:** a lower one also applies to tunnel
  and `JUMP` frames, which have no FEC.

## Bench checks before merge

1. Tag, replay and epoch redraw: vectors plus a live restart of each end.
2. Synced jump both ways, including a lost `JUMP`, a killed end mid-trial,
   and a power cut before commit.
3. Scan finds a linked and an unlinked camera on DFS and non-DFS channels.
4. Tunnel at its cap both ways with video at its home rate: video expiries
   and broken frames, RC delay, per ground chip.
5. D33 retry A/B, both ends, each adapter.
6. CPU on the SSC338Q with the tunnel at its cap (SipHash over 1,400 bytes
   runs under the state lock), and retune time per chip.

## Operator rulings (2026-11-22)

1. D28–D30 as proposed; the link id random, kept in a file.
2. Scan from a health-page button, all 5 GHz 20 MHz channels, DFS included.
3. Camera channel settable from the ground: a simplified synced jump.
4. RC and telemetry inside the tunnel; an RC priority slot, aired once, at
   one MCS below the floor.
5. Tunnel: MTU 1400, 4 KiB burst, cap 500 kbit/s, port 14550 exempt, IPv6
   off; integrated into `now_link`.
6. Retry limit 5–7 to be tested against 16 with FEC, both ends, several
   adapters.
7. Core up to 1,500 lines.
8. No authentication on the health page.

Reviews: three passes on 2026-11-22 (one agent each), every finding folded
in above except the health-page authentication (ruled out). Final verdict
of the third pass: **ready to build.**
