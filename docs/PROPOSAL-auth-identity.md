# Proposal: open video, a PSK-locked control link, camera identity, user scan

Status: **proposed, not ruled** (2026-11-22, revised the same day after the
operator's direction). D28–D30 accepted by the operator as written; D31 and
D32 amended by the operator the same day (health-page scan; one set-channel
command; an IP tunnel with a rate cap). Rows become final in the
implementation PR. Nothing here is in `ARCHITECTURE.md` or `WIRE.md`
yet. Once the operator rules, the accepted rows move into the D-table and
the wire change becomes WIRE version 3 in the same commit, and this file is
deleted.

## The model

An HDZero-like video link:

- **The camera works on its own.** It boots on its configured channel with
  an identity of its own and sends video. Nothing has to be paired before a
  ground can watch it.
- **A ground finds a camera by scanning, when the user asks.** It lists what
  it hears; the user picks one. The ground never moves by itself.
- **Video is open.** Any ground that picks the camera sees it.
- **The control link only works with a matching PSK on both ends.** It
  carries remote control, telemetry and anything IP-like. Without the key,
  video still works and control does not.

The operator's constraints: lean, no encryption, and none of waybeam-link's
command-and-control (claim, CSA, quickconnect, scout). The one exception is
a single PSK-locked "set channel" command (D32).

## Why

- **The link id collides today.** Every unit ships with link id `5742`, so
  two cameras on one channel share addresses. Seen on 2026-11-21: .232
  booted onto the CV610's link and channel (`BENCH.md`, the 8733BU live run).
- **Finding a camera means editing config.** On 2026-11-22 channel 36 went
  bad, and recovering took a config edit on the camera and a restart of the
  ground with a new `--channel`.
- **The control stream is unauthenticated** (`ARCHITECTURE.md` §9). Remote
  control over it needs a key before flight.

## Proposed rows

| Row | Proposal |
|---|---|
| D28 | **Video is open.** Video DATA and RECEIPTs carry no tag. Any ground configured with (or that has picked) a camera's channel and link id receives its video, as with HDZero. A ground that ACKs is still that camera's one peer (1:1, D1). |
| D29 | **The control stream needs the PSK at both ends.** Each end may hold one 128-bit pre-shared key. Every control DATA frame ends in an 8-byte SipHash-2-4 tag over the epoch the sender holds for its peer, addr2, addr3, the link header and the payload. A receiver delivers a control frame only when the tag verifies against its own current epoch, so a frame recorded before this process started cannot be replayed. **Control keeps its own replay state** (the sender's epoch and the highest counter), changed only by frames whose tag verified, and a short list of retired sender epochs that are never accepted again; an untagged video frame can therefore never reset it (review B1). An end without a PSK neither sends nor accepts control. A failed tag is dropped and counted (`rx.bad_tag`); the health page (D25) shows `control: no key`, or `control: key mismatch` after 1 s of failed tags and none verified while the link is up. Video is unaffected either way. |
| D30 | **The camera's link id is its own.** On first start the camera draws a random 16-bit id (`getrandom`) and keeps it in `/etc/waybeam-now/link_id`; it is stable from then on, and differs between cameras. `--link-id` stays as an override. On a 1-in-65,536 collision, the user changes one camera's id. (Operator, 2026-11-22: random instead of the factory MAC, which devourer only reads after bring-up, after the id is needed, and which cheap boards may share.) |
| D31 | **Scanning is a user action on the ground, from the health page.** A scan button on the ground's health page (D25) makes the running `now_link` step through every 5 GHz 20 MHz channel (36–48, 52–64, 100–144, 149–165; about 25), listening about 150 ms on each, and list every camera heard: channel, link id, RSSI, and whether video is flowing. The camera's blind video and receipts while down (D23, receipts every 25 ms) are what it hears; nothing is sent to it. The user picks one; the ground retunes to it, stores that channel and link id in its config, and keeps them until the next pick. The ground never scans or changes channel on its own. This amends §1 "not in scope: channel switching" for this ground action only. |
| D32 | **Remote control and IP ride the control stream inside one tunnel; one link command, the synced jump.** RC, telemetry and IP are all IP packets through `now_tun` (below), the only user of `--control-in`/`--control-out`; RC and telemetry are plain UDP over `10.5.0.0/30`, straight into the hub's existing UDP CRSF input. Control sources police themselves; `now_tun` caps its own rate. `now_link` carries exactly one command of its own, the **synced jump** (below): no claim, no CSA negotiation, no other commands. |

## Wire changes (WIRE version 3)

- **Version nibble 3.** A version 2 receiver drops every frame, so both ends
  update together.
- **Control DATA only:** an 8-byte tag, little-endian, after the payload:
  `SipHash-2-4(PSK, peer_epoch || link header || payload)`. Here `peer_epoch`
  is the 4-byte epoch the sender holds for its peer. It is not carried on
  the air; the receiver supplies its own epoch.
- **A control frame is never sent before the sender holds a peer epoch,**
  that is, before it has heard the peer.
- **Video DATA and RECEIPT are unchanged.** The video ceiling stays 3800
  bytes. The control ceiling is 3792, so that 24 + 12 + 3792 + 8 stays within
  the MT7612U's 3836 (D27).
- **Receiver rules (WIRE §7, step 6):** a control DATA frame is delivered only
  if its tag verifies; otherwise it is dropped and counted.
- **Examples (WIRE §10):** one new byte vector with a fixed PSK and epoch,
  and one with a bad tag.

## Synced jump (D32)

A simplified version of an 802.11 channel switch announcement (hostapd's
CSA): the initiator announces "channel X in N ms", repeated with the
remaining time, and both ends switch at the same moment.

- **Command.** A link command is a tagged control DATA frame with flags
  bit 2 set; it is never delivered to `--control-out`. `JUMP` carries the
  new channel and the milliseconds left. The ground sends it every 50 ms for
  500 ms, the count decreasing. The time is relative, so no clock sync is
  needed; each end's error is one frame's latency.
- **Camera.** On the first authentic `JUMP` to a channel it allows, it arms
  the jump and takes the deadline from the latest repeat. It does not
  answer.
- **Both ends at zero:** retune with `SetMonitorChannel` (it re-applies the
  TX power offset; `FastRetune` does not).
- **Commit or revert, the same rule on both ends.** If the link comes up on
  X within 10 s (receipts from the peer, D20), each end writes X to its
  channel file. If not, it goes back to the old channel and writes nothing.
  A power cut before the commit therefore boots on the old channel, and the
  peer reverts within 10 s.
- **Failure costs at most about 10 s of video.** If the camera missed every
  repeat, the ground jumps alone, hears nothing, and comes back; if the
  ground failed, the camera comes back.
- **Replay** of an old `JUMP` is refused by the control replay state (D29).
- **Channels:** the camera accepts any 5 GHz 20 MHz channel, DFS included
  (operator, 2026-11-22). devourer has no radar detection and no regulatory
  database; compliance is the operator's.
- **Channel file:** one value per end, written atomically (temporary file,
  fsync, rename) and read by the boot script. The shell-sourced `ARGS` line
  is not edited.

## IP tunnel: `now_tun`

- A separate process on each end (D8), about 100 lines of C, beside
  `now_link`. `now_link` does not change.
- Opens a TUN interface: camera `10.5.0.1/30`, ground `10.5.0.2/30`, IPv6
  off. **MTU 1400**, so one frame's full retry chain at MCS2 (about 15 ms)
  stays inside video's 20 ms host deadline; a 3792-byte frame's chain is
  about 30 ms and would expire video (review T3). Traffic from a 1500-byte
  LAN fragments, or the ground clamps the TCP MSS.
- Each IP packet read from the interface is one datagram to `now_link`'s
  `--control-in`; each datagram from `--control-out` is one packet written
  to the interface.
- **Rate cap: 500 kbit/s, 4 KiB burst** (token bucket), about 3–4 % of the
  air at MCS2. A packet over the cap is dropped and counted; TCP backs off.
  The reason: control has strict priority over video (D13), so an
  unthrottled copy through the tunnel would take video's airtime. Enough for
  SSH, MAVLink and a web UI, not for bulk transfers. **The CRSF UDP port is
  exempt from the cap**, so a transfer never drops RC.
- **RC lane (operator, 2026-11-22: a priority input for UDP CRSF).**
  Packets to the CRSF port go to a third `now_link` input, `--rc-in`: a
  one-slot lane where a new packet replaces the waiting one (counted), sent
  before all other control and video, with a 20 ms host deadline.
  - **Aired once, no retries:** an RC frame goes to the link's group
    address, as blind video does while down (D23), so the chip sends it once
    and waits for no ACK. The next packet supersedes it anyway. The receiver
    already accepts group-addressed DATA (WIRE §7). It is still tagged (D29).
  - **One step below the floor (operator, 2026-11-22; amends D16 for this
    lane only):** RC goes at `kFloorMcs - 1`, today MCS1: about 100 µs per
    ~100-byte frame, under 2 % of the air at 150 Hz, and more range than
    video. If a future mode raises the floor, RC follows. The tunnel and
    other control stay at the floor: a 1400-byte frame one step lower costs
    about twice the airtime.
  - **Limit:** devourer has no per-frame queue select, so an RC frame can
    still wait in the chip behind one video frame's retry chain (about
    10–30 ms worst case, ARCHITECTURE §5.2). To be measured, with the
    session retry limit at 16 and at 7 (D21), FEC on.
  - On the far end it leaves through `--control-out` like any control
    frame; the wire is unchanged.

## Configuration and interface

- **Camera:** `--channel` only. The link id comes from D30. `--psk FILE` is
  optional: without it, control is off.
- **Ground:** `--channel` and `--link-id`, as written by the last pick, and
  an optional `--psk FILE`.
- **PSK file:** 32 hex characters, readable by root only (`now_link` refuses
  a looser mode). `--gen-psk` prints a new key from `getrandom`.
- **Scan:** a button on the ground's health page (D31). The running
  `now_link` retunes through the channel list, shows what it heard, and on
  the user's pick retunes and writes `--channel`/`--link-id` to its config.
- **Set channel (D32):** from the ground's health page, PSK required on
  both ends; a synced jump, and both ends go back after 10 s without the
  link on the new channel.

## Cost and what is reused

- **SipHash-2-4:** about 100 lines, copied from waybeam-p2p `src/auth.cpp`
  (same author; tested there against the reference vectors). It serves both
  the tag (D29) and the id hash (D30). No Monocypher, which would only be
  needed for encryption.
- **CPU:** one hash per control frame (at most a few hundred a second).
  Video is not hashed. Negligible.
- **Scan:** devourer's `FastRetune` (RX only); the jump uses `SetMonitorChannel`. 25 channels
  at 150 ms is about 4 s, during which the ground's live link is down.
- **`now_tun`:** about 100 lines, its own binary, not in the core.
- **Lines:** about 500 new, about 150 of them in the core (review N4). §10
  sets the core at about 1k lines; the count is shown at the PR review. Core guardrail
  (§10) checked at review.

## Counterparts and limits

- **Anyone can watch the video,** by design (D28), as with HDZero or analog.
- **Anyone can jam, and can read control.** There is no encryption, by
  ruling.
- **A second ground that picks the same camera and ACKs** shares the
  camera's peer address with the first. Both answer, and the link misbehaves
  for both. 1:1 is the contract (D1). A scan shows whether a camera's video
  is already flowing to someone.
- **The ACK responder answers any frame to its address.** A forger can make
  the camera believe a video frame landed. Receipts are the liveness truth
  (D20, D25), and only control needs to be unforgeable.
- **A scan only finds cameras on the listed channels.**

## Operator answers (2026-11-22)

1. Scan: a health-page button from the start (not a CLI).
2. Channels: all 5 GHz 20 MHz channels, DFS included.
3. Camera channel: settable from the ground over the PSK-locked control
   link, with a 10 s revert.
4. IP: a tunnel adaptor with a rate cap; RC and telemetry inside it.
5. Link id: random, kept in a file (not from the factory MAC).
6. Set channel: a simplified synced jump, as hostapd's CSA; DFS included.
7. Tunnel: all review fixes (MTU 1400, 4 KiB burst, CRSF exempt, IPv6 off,
   cap inside `now_tun`, a bench check of video behind tunnel traffic).

## Review (2026-11-22, one agent) folded in

B1 control replay state (D29); B2/B3 synced jump with one commit rule
(D32); S1 scan matches the address prefix `02 57 4E ?? ?? FF` and reports
from receipts; S2 the ground mutes TX while scanning and retunes under the
TX lock; S3 skip the first 10 ms of each dwell, dedupe by link id, warn
that video stops for 4–5 s; S5 enforce 3792 for control and a tagged
payload of at least 9 bytes; S7 a pick that changes the link id writes the
config and restarts `now_link`; N1 addr2/addr3 in the tag; N2 a control
datagram waits for a peer epoch rather than being dropped; N3 the channel
file. T5 bench check: tunnel at its cap both ways, video at its home rate,
count video expiries and broken frames.
