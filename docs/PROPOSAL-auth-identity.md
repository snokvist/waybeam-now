# Proposal: PSK authentication, link identity, ground channel search

Status: **proposed, not ruled** (2026-11-22). Nothing here is in
`ARCHITECTURE.md` or `WIRE.md` yet. Once the operator rules, the accepted
rows move into the D-table and the wire changes become WIRE version 3 in
the same commit, and this file is deleted.

## Why

- **No authentication.** Any radio on the channel that knows the link id can
  inject video and control (`ARCHITECTURE.md` §9: "the control stream is
  unauthenticated"). Remote control over the control stream needs that
  closed before flight.
- **Collisions.** Every unit ships with link id `5742`, so two pairs on one
  channel share addresses. Seen on 2026-11-21: .232 booted onto the CV610's
  link and channel (`BENCH.md`, the 8733BU live run).
- **Channel changes need both ends edited.** On 2026-11-22, channel 36 went
  bad: an 8812EU next to the ground got 2.4–3.7 Mbit/s there, against 13 on
  channel 100. Recovering took a config edit on the camera and a restart of
  the ground with a new `--channel`.

The operator's constraints: no encryption, lean, and none of waybeam-link's
command-and-control (claim, CSA, quickconnect, scout).

## Proposed rows

| Row | Proposal |
|---|---|
| D28 | **Authentication, no encryption.** Both ends hold one 128-bit pre-shared key (PSK). Every frame, DATA on both streams and RECEIPT, ends in an 8-byte SipHash-2-4 tag keyed by the PSK. A frame with a bad tag is dropped and counted (`rx.bad_tag`); it never adopts an epoch, counts as heard or reaches a socket. Payloads stay in the clear. |
| D29 | **Replay is closed by binding the receiver's epoch.** The tag covers the frame and the epoch the sender holds for its peer. A receiver accepts a control DATA or a RECEIPT only when the tag verifies against its own current epoch. It accepts a video DATA against its own epoch or against 0, so blind video still goes out before the camera has heard a ground (D23). A frame recorded before this process started cannot verify. |
| D30 | **The link id comes from the PSK.** `link_id` = the low 16 bits of SipHash-2-4(PSK, "waybeam-now link id"), and `--link-id` is removed. Pairing is giving a camera and a ground the same PSK file. Different pairs get different addresses with no coordination; on a 1-in-65,536 collision, the tags still keep the two pairs apart. |
| D31 | **The ground searches; the camera never moves.** The camera stays on the channel in its config. A ground whose link has been down for 2 s steps through its channel list. It dwells 150 ms on each and stays on the first channel where a frame verifies (D28). While up it never moves. No message is sent to drive the search: the camera's blind video and receipts (D23, every 25 ms) are the beacon. This amends §1 "not in scope: channel switching" for the ground only. |
| D32 | **Remote control rides the control stream, through relays.** CRSF and telemetry go as opaque control datagrams (D13, MCS2 D16, 200 ms deadline), relayed to and from UDP by a separate process on each end (D8; `socat`, as video is today). `now_link` gets no command set, no claim and no remote actuation. |

## Wire changes (WIRE version 3)

- **Version nibble 3.** A version 2 receiver drops every frame, so both ends
  update together.
- **Tag:** 8 bytes, little-endian, after the payload, on every frame:
  `SipHash-2-4(PSK, peer_epoch || link header || payload)`. Here
  `peer_epoch` is the 4-byte epoch the sender holds for its peer, or 0 if it
  holds none. It is not carried on the air; the receiver supplies its own
  epoch, and for video retries with 0.
- **Payload ceiling:** the MT7612U limit stays 3836 bytes without the FCS
  (D27). 24 + 12 + payload + 8 ≤ 3836, so the DATA payload ceiling becomes
  **3792** (was 3800). venc's defaults (1400; ≤ 3788, or ≤ 3780 with FEC) are
  already under it.
- **RECEIPT:** 24-byte payload plus the tag; 72 bytes on the air with the FCS.
- **Receiver rules (WIRE §7):** a new step between 3 and 4. Verify the tag
  (control and receipt against this end's own epoch; video against it, then
  0), and drop and count on a failure. Epoch adoption (step 4) therefore only
  ever follows an authentic frame.
- **Examples (WIRE §10):** new byte vectors with a fixed PSK, both epoch
  cases and one bad tag.

## Configuration

- `--psk FILE`: 32 hex characters, the 16 bytes. The file is readable by
  root only, and `now_link` refuses to start on a looser mode. A missing PSK
  refuses start too, because there is no unauthenticated mode.
- `--gen-psk`: prints a new key from `getrandom`.
- `--channels LIST` (ground only, D31), for example `36,40,44,48,100,104,...`.
  `--channel` stays the starting channel, and the camera's only channel.
- The health page (D25) gains the current channel, the search state and
  `bad_tag`.

## Cost and what is reused

- **SipHash-2-4:** about 100 lines, copied from waybeam-p2p `src/auth.cpp`
  (same author; tested there against the reference vectors). No Monocypher:
  it is only needed for encryption, which is not proposed.
- **CPU (estimate, to measure):** at the 8 Mbit/s cap that is about 1 MB/s
  hashed. 64-bit SipHash on a 32-bit Cortex-A7 is roughly 10 cycles per
  byte, so under 1 % of one core on the SSC338Q. Each control frame or
  receipt is one verify; a video frame is at most two.
- **Search:** devourer's `FastRetune` (intra-band). A full 25-channel list is
  about 4 s worst case; a short list is quicker.
- **Lines:** roughly 300 in `now_core`/`now_link` plus tests. Core guardrail
  (§10) checked at review.

## Counterparts and limits

- An attacker can still **jam**, and can still **read** video and control:
  there is no encryption, by ruling.
- A forged frame costs the receiver one or two hashes and a counter; it
  cannot change link state.
- **The ACK responder answers any frame to its address, tag or not.** A
  forger can therefore fake ACKs to the camera's own address. That only
  makes the camera believe a frame landed. Receipts, which are tagged, stay
  the liveness truth (D20, D25).
- **Search only finds cameras on the ground's list.** A camera moved to a
  channel off that list is never found.
- **A 16-bit id can collide** (D30). The pairs then share addresses and the
  ACK responder: tags keep each pair's data apart, but airtime is shared.
  Changing one PSK fixes it.

## Open questions for the operator

1. Tag video too (proposed: yes, 8 bytes per frame), or only control and
   receipts?
2. The 2 s down time before searching, and the 150 ms dwell.
3. The ground's default channel list: all of UNII-1 and UNII-3 plus 100–144,
   or only the non-DFS channels?
