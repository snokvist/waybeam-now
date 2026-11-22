# Proposal: open video, a PSK-locked control link, camera identity, user scan

Status: **proposed, not ruled** (2026-11-22, revised the same day after the
operator's direction). Nothing here is in `ARCHITECTURE.md` or `WIRE.md`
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
command-and-control (claim, CSA, quickconnect, scout).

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
| D29 | **The control stream needs the PSK at both ends.** Each end may hold one 128-bit pre-shared key. Every control DATA frame ends in an 8-byte SipHash-2-4 tag over the link header, the payload and the epoch the sender holds for its peer. A receiver delivers a control frame only when the tag verifies against its own current epoch, so a frame recorded before this process started cannot be replayed. An end without a PSK neither sends nor accepts control. A failed tag is dropped and counted (`rx.bad_tag`), and the health page (D25) shows `control: no key` or `control: key mismatch`. Video is unaffected either way. |
| D30 | **The camera's link id is its own.** By default, `link_id` = the low 16 bits of SipHash-2-4 (fixed key) over the camera radio's factory MAC (devourer `GetPermanentMacAddress`). It is stable across boots, with nothing stored, and differs between cameras. If the chip reports no MAC, a random id is drawn once and kept in `/etc/waybeam-now/link_id`. `--link-id` stays as an override. On a 1-in-65,536 collision, the user changes one camera's id. |
| D31 | **Scanning is a user action on the ground.** A scan steps through the ground's channel list, listening about 150 ms on each, and reports every camera heard: channel, link id, RSSI, and whether video is flowing. The camera's blind video and receipts while down (D23, receipts every 25 ms) are what it hears; nothing is sent to it. The user picks one, and the ground stores that channel and link id and keeps them until the next pick. The ground never scans or changes channel on its own. This amends §1 "not in scope: channel switching" for this ground action only. |
| D32 | **Remote control rides the control stream through relays.** CRSF, telemetry or IP datagrams go as opaque control datagrams (D13, MCS2 per D16, 200 ms deadline), relayed to and from UDP by a separate process on each end (D8; `socat`, as video is today). `now_link` gets no command set, no claim and no remote actuation. |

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

## Configuration and interface

- **Camera:** `--channel` only. The link id comes from D30. `--psk FILE` is
  optional: without it, control is off.
- **Ground:** `--channel` and `--link-id`, as written by the last pick, and
  an optional `--psk FILE`.
- **PSK file:** 32 hex characters, readable by root only (`now_link` refuses
  a looser mode). `--gen-psk` prints a new key from `getrandom`.
- **Scan:**
  - `now_link --scan [--channels LIST]` on the ground runs one scan, prints
    JSON (one object per camera heard) and exits. The adapter must be free,
    so the ground link is stopped first.
  - A ground UI calls it, shows the list and writes the pick to the config.
  - A button on the health page could do the same later. Proposed: the CLI
    first, because it needs no runtime retune.

## Cost and what is reused

- **SipHash-2-4:** about 100 lines, copied from waybeam-p2p `src/auth.cpp`
  (same author; tested there against the reference vectors). It serves both
  the tag (D29) and the id hash (D30). No Monocypher, which would only be
  needed for encryption.
- **CPU:** one hash per control frame (at most a few hundred a second).
  Video is not hashed. Negligible.
- **Scan:** devourer's `FastRetune`, or one `--channel` bring-up per step.
  25 channels at 150 ms is about 4 s.
- **Lines:** roughly 200 in `now_core`/`now_link` plus tests. Core guardrail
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

## Open questions for the operator

1. Scan as a one-shot CLI first (proposed), or a health-page button from the
   start?
2. The scan's default channel list: UNII-1, 100–144 and UNII-3, or the
   non-DFS channels only?
3. Should the camera's channel be settable from the ground over the control
   link (PSK-locked), or stay a camera config value only (proposed: config
   only)?
