# waybeam-now: architecture

Status: **redesigned 2026-11-20** by operator ruling. The redesign followed
two independent proposals, one by Opus and one by Fable, and on-air evidence
that the first design's host-side flow control fought the use case
(`docs/BENCH.md`, entries of 2026-11-20 from "cells 1 and 2 and `now_link`:
RTL8812EU" on). The first design is archived in `docs/archive/ARCHITECTURE-v1.md`;
BENCH entries before this date cite its section numbers. Rows marked D are
the operator's rulings. Every other number is a best guess with the
measurement that would overturn it (section 9). The wire format is in
`docs/WIRE.md` (version 3 since 2026-11-22: the control tag, D29; version 2 since 2026-11-21: datagrams up to 3800 bytes, D27).

## 1. What it is

A strictly 1:1 link layer in the spirit of ESP-NOW: no association, a peer is
an address, and delivery is the chip's own hardware ACK and retry. It carries
opaque datagrams for a low-latency video stream and one control stream, at a
fixed rate and a fixed power, and states only whether the link is up.

**The idea: let the chip deliver and expire; the host only orders, prioritises,
watches liveness and counts.** The chips already retry (about 1.04 airings
per frame near field) and can drop a frame that has waited too long. The host
does not model the air, throttle on feedback or adapt the rate.

For **low to medium range, with low latency and robustness**. It sits beside
the range-first links (p2plink, waybeam-link) and does not replace them.

Not in scope: range, rate adaptation, RX diversity (except a ground's
receive-only ear, D35), spectators, FEC, software ARQ, encoder control,
channel switching (except the user's scan and pick, D31), negotiation,
fragmentation.

## 2. Decisions (operator)

| # | Decision |
|---|---|
| D1 | Strictly 1:1. |
| D2 | Main goal: low-latency video. (2026-11-20 redesign: nothing adapts automatically; first ruled with link rate and sender throughput adapting. 2026-11-21: one exception, D23. 2026-11-26: outside the link, venc's FEC may follow the link state, D40. 2026-12-07: the auto mode moves video's rate and cap from the camera's receipts, D46. 2026-12-17: a camera's link goes down early when nothing comes back, D49.) |
| D3 | A pure link layer that only states whether it is up and makes no calls into applications. It carries opaque datagrams and knows nothing of the encoder, with one exception on the ground end: before `--video-out` it rebuilds lost video packets from venc's RS parity (coordination `protocols/venc-fec.md`) and forwards video only, never the parity. A stream without parity passes untouched. (Amended 2026-11-21, operator.) Audio rides the video socket and `--video-out` (venc `outgoing.audioPort: 0`; Opus, PT 98, its own SSRC): the filter passes it untouched, so it has the chip's retries but no parity, and it can lead video by up to the filter's hold, about 50 ms. Consumers split audio from video by payload type. (2026-11-22, operator: audio on 5600, no separate audio output.) |
| D4 | Sender applications are steered by pluggable adaptors, one per application, outside the link. waybeam_venc needs none (2026-11-20). 2026-11-26: it has one, `wbn_venc` (D40). |
| D5 | Backpressure is not the feedback lever: it causes delay and frame decimation. (Clarified 2026-11-20: backpressure inside the link is allowed; it must not be the way the encoder learns to slow down. 2026-11-20 redesign: a full input queue drops its oldest datagram; the link never holds an application's socket. Amended by D37, 2026-11-24: camera video holds.) |
| D6 | 2026-11-20 redesign: one fixed video rate, the home rate, set by the operator. No rate loop and no trial copies. (First ruled: the fastest rate that works, plus one robustness lever.) 2026-11-26: in the 12 Mbit/s mode a home rate of MCS2 is sent at MCS3 (D39). 2026-12-04: the rate is the mode's, not a setting of its own (D45). |
| D7 | Publish one capacity figure: the cap while the link is up, 0 while it is down; it never follows the radio (2026-11-20, §6). The cap is the mode's (D39). 2026-11-28 (operator): the cap while down too; the link byte says down (D44). |
| D8 | Adaptors are separate processes; the boundary must be lean (low-power embedded). |
| D9 | Its own repository, `snokvist/waybeam-now` (2026-11-19). |
| D10 | Target adapters: RTL8733BU, RTL8812BU, RTL8812CU, RTL8812EU. The protocol works on their lowest common denominator. 2026-11-21 (operator): plus the RTL8812AU, on either end, and the MT7612U, **ground only**. Only the RTL8733B, 8812A, 8822B, 8822C and 8822E backends program the chip lifetime (devourer reports it as `tx_ac_lifetime_ok`, which also needs the 8812A's or 8822B's 3 bulk-OUT endpoints), so `now_link` refuses any other adapter on the end that sends video. The RTL8812AU needed devourer Jaguar1 work (data on BE, lifetime, RX filters, TX-report BMC; upstream since 2026-11-24); it skips BE fast retry, which cost it half its saturated throughput, while the lifetime alone still bounds stale video (`docs/BENCH.md`). The MT7612U has no chip lifetime, so it cannot bound stale video (D20), and `now_link` refuses it on the end that sends video. Its ACK timeout is fixed by the chip (D22), and it has no RX filters (D24) and no TX reports (D25). None of these touch the ground's role: video flows camera → ground, and receipts go to the group address and air once. Its MAC strips the FCS, so every frame counts as `unverified` (§7.1). 2026-12-27 (operator): plus the MT7921 and the MT7922 on PCIe, **ground only**, for the same reasons: no chip lifetime, a fixed ACK timeout, inert RX filters, no FCS. They do have TX reports. They need a `NOW_PCIE` build, the default on a Linux PC, and devourer's ACK support for them (OpenIPC/devourer#664), which the vendored one has since 2026-12-28 (#127). 2026-12-31 (operator): the RTL8733BU is **camera only**. It sends LDPC and cannot receive it, and a camera's video is LDPC-coded (D53), so `now_link` refuses it, and any adapter whose driver says it receives no LDPC, as a ground (`--role 1`) or as its ear (D35). |
| D11 | Not a range link: low to medium range with robustness, low latency and versatility. |
| D12 | The local interface is Unix datagram sockets. No shared memory in the link. (2026-11-20, for now: an output may also be UDP, `udp://A.B.C.D:PORT`. Inputs stay Unix.) |
| D13 | Two streams, video and one control stream, strict priority, control first. |
| D14 | Throughput is capped at 8 Mbit/s, as an architecture limit. 2026-11-26 (operator): or at 12 Mbit/s, in the second mode (D39). |
| D15 | Rates that cannot carry the cap are cut: the home rate is one of MCS2 to MCS5, and selects only overhead and latency, not throughput. 2026-11-26: in the 12 Mbit/s mode MCS2 cannot carry the cap, so video is never sent below MCS3 there (D39). 2026-12-04: no home rate to choose; each mode carries its video rate (D45). |
| D16 | Receipts and control always go at the floor rate, MCS2. 2026-11-28: at MCS1 in the range mode, a ground's following its camera's (D44). |
| D17 | The RTL8812BU is assumed to work as a sender; trials prove or disprove it. (Cells 1–3 passed, `docs/BENCH.md`.) |
| D18 | Open questions are closed with best guesses so a build can start; the bench decides. |
| D19 | Transmit power is fixed: one level, set by the operator (changeable live since D43). |
| D20 | 2026-11-20 redesign: stale video is bounded inside the chip (AC-queue lifetime and fast retry, §5.2), not by host flow control (D37 adds one: video holds its input socket; still no pacer). The in-flight bound, write-off, tail-loss arithmetic and pacer are removed. The receipt is a liveness and statistics beacon and never holds DATA back while the link is up. |
| D21 | 2026-11-20 redesign: the video age budget is 20 ms in the host queue plus 68 ms in the chip (first: 60 ms in the host; the chip first 20 ms, raised to 68 ms by the operator on 2026-11-21 after bench: a 20 ms lifetime dropped the tail of every IDR-sized frame, 10.6 % of frames against 0.3 % at 68 ms). Retry limit 16 (operator, 2026-11-20, after bench: 7 dropped frames at near field and bought no latency, since the chip lifetime is now the age bound); the attenuator sweep confirms it. Superseded by D33: 7. The host video deadline is 200 ms since D37 (2026-11-24): the hold bounds the host wait, and a 20 ms deadline dropped datagrams mid-frame. |
| D22 | 2026-11-21: the ACK timeout is 64 µs, and 64 is also its floor (operator, after bench: 128 → 64 saved 57–72 µs per failed attempt with no loss on a live peer; below 64 nothing more is saved). The link is for short to medium range, up to 500 m; devourer's sizing puts 64 µs at about 1 km one way. |
| D23 | 2026-11-21: while the link is down, DATA keeps going, addressed to the link's group address: the chip sends each frame once and waits for no ACK, and the peer delivers whatever it hears. Back to the peer address as soon as the link is up. The statement still says 0 while down (D7). It lets video through when the return path (ACKs, receipts) fails first, at the cost of breakup. Blind video goes at the floor rate, MCS2 (operator, 2026-11-21): no retry covers a blind frame, MCS2 has about 6–7 dB more margin than the default MCS4, and it still carries the cap. (First ruled, 2026-11-20: link down stops DATA and flushes the video queue; the operator replaced that.) 2026-11-26: at MCS3 in the 12 Mbit/s mode, whose cap MCS2 cannot carry (D39). 2026-12-07 (operator, after a walk test): a ground reports its camera's blind sending, `/live` `blind`, from the group address of the camera's DATA frames, while they keep coming (1 s, as D46's rung), so its display can tell blind video from none. 2026-12-17: on a camera blind starts after about a third of a second when neither a receipt nor an ACK comes back (D49), not after the full second. |
| D24 | 2026-11-21 (operator): the chip RX filters are on. Control frames are dropped at the MAC (devourer `rx.drop_ctrl`; the MAC still acts on the ACKs for its own frames), and unicast to other addresses too (`rx.own_addr_only`) whenever the ACK responder is armed, since that sets the address the filter matches. Measured on the camera: CPU 155 → 113 ms/s on a busy channel, 135 → 110 on a quiet one; retry share, receipts and loss unchanged (`docs/BENCH.md`, 2026-11-21). |
| D25 | 2026-11-21 (operator): a link health report. Each second `now_link` judges good, degraded or down from the peer's receipts, its own receiver counters and the chip's TX reports (one frame in 8; `--tx-report N`, 0 = off, the airings and chip-drop reasons then never fire), with the reasons, and serves it as JSON (`GET /health`), a live snapshot (`GET /live`, every 50 ms since 2026-12-13) and one phone-sized page with graphs (`GET /`) on TCP 8093 (`--http-port`, 0 = off). It only reports: nothing in the link acts on it (D2). Rules and thresholds: `include/now/health.h`. 2026-11-23 (operator): lost frames, sent or received, are a reason only above 1 % of the second's frames (`kHealthLossPct`); the counts are still reported. 2026-12-13 (operator): `/live` is rebuilt every 50 ms (it was 250), so a ground app can draw a health bar 15 times a second (now-studio's Fly window, now-studio #55); its counters already move per frame, and a client polling at 250 ms is unaffected. `--live-out PATH` also sends each snapshot as one datagram, the same bytes `GET /live` serves, so that app reads it without polling (§7); one nobody is listening for is dropped. 2026-12-17: one exception to "it only reports", D49: a camera's link reads the TX reports for its early link-down (with `--tx-report 0` that never fires). |
| D26 | 2026-11-21 (operator): STBC on every frame from a sender with two TX chains (RTL8812BU, CU, EU), in both link states. The RTL8733BU has one and sends without, but receives STBC: STBC needs two antennas only at the sender. All four chips verified (BENCH 2026-11-21). `RadioCfg::stbc`; `now_bench --no-stbc` for an A/B. 2026-12-04 (operator): `now_link --no-stbc` for a board whose second TX chain sends badly; the Maruko bundle sets it (BENCH 2026-12-04). |
| D27 | 2026-11-21 (operator): WIRE v2. A datagram may be up to 3800 bytes (was 1420). 3800 is the ceiling: devourer's MT7612U RX MAC silently drops an MPDU over 3836 bytes. The producer chooses the size; venc's default stays 1400. Near field, 60 fps, FEC off: 3700-byte datagrams cut datagrams per frame from 15.8 to 6.0 and broken frames from 5.2 % to 2.0 %, with loss per datagram not higher (BENCH 2026-11-21). 2026-11-27 (operator): on a camera that runs `wbn_venc` the size is the mode's standard, 1400 bytes in the 8 mode and 2200 in the 12 mode, which the adaptor holds (D40). |
| D28 | 2026-11-22 (operator): **video is open.** Video DATA and RECEIPTs carry no tag. Any ground configured with a camera's channel and link id receives its video, as with HDZero. A ground that ACKs is still that camera's one peer (D1). |
| D29 | 2026-11-22 (operator): **control needs the PSK at both ends.** Each end may hold one 128-bit pre-shared key (`--psk FILE`). Every control DATA frame ends in an 8-byte SipHash-2-4 tag keyed to the receiver's control nonce, which each end announces in its receipts (WIRE §4, §5). A receiver delivers control only when the tag verifies and the control replay state passes; only verified frames change that state, and a verified frame from a new sender epoch moves the receiver to a new nonce instead of being delivered, so nothing recorded earlier verifies again (WIRE §7, step 6). An end without a PSK neither sends nor accepts control. No encryption. |
| D30 | 2026-11-22 (operator): **the camera's link id is its own.** On its first start a camera draws a random 16-bit link id (never 0) and keeps it in its state directory (`--state DIR`, default `/etc/waybeam-now/state`, file `link_id`); from then on it is stable, and it differs between cameras. `--link-id` only seeds a camera without the file. On a 1-in-65,536 collision the user changes one camera's id. Random, not from the factory MAC: devourer reads the MAC only after bring-up, and cheap boards may share one. |
| D31 | 2026-11-22 (operator): **scanning is a user action on the ground, from the health page.** The scan button makes the running ground mute its TX and listen about 150 ms on each 5 GHz 20 MHz channel (36–48, 52–64, 100–144, 149–165: 25, DFS included), then return to its own. It lists every camera whose receipts it heard: channel, link id, RSSI, whether a ground is linked (the receipt's `heard_ago`) and whether it has a key. The user picks one; the ground writes that channel and link id to its state directory and exits, and the service's restart loop starts it on the pick. The ground never scans or changes channel by itself. This amends §1 "not in scope: channel switching" for these user actions only. |
| D32 | 2026-11-22 (operator): **control is an IP tunnel inside `now_link`; one link command, the synced jump.** With a PSK and `--tun`, `now_link` opens a TUN interface (camera 10.5.0.1, ground 10.5.0.2, MTU 1400, IPv6 off) and every IP packet is one control datagram, capped at 500 kbit/s with a 4 KiB burst; UDP to port 14550 has its own 200 kbit/s cap. RC and telemetry are plain UDP over it to the hub's CRSF/telemetry port, 14550. The ground's CRSF RC frames take a newest-wins RC slot, aired once to the group address at one MCS below the floor (amends D16 for that slot). `now_link` carries exactly one command of its own, the synced jump: no claim, no CSA negotiation, no other commands. (Amends D8 for the tunnel: it is in-process, not an adaptor.) The jump (2026-11-22, as proposed): the ground announces JUMP every 50 ms for 500 ms (WIRE §4); both ends retune with `SetMonitorChannel` at the deadline; each keeps the new channel in its state directory only after a receipt captured after the retune says the peer hears it (`heard_ago` ≤ 1) and the link has then stayed up 2 s, else it goes back to the stored channel 10 s after the retune (2026-12-31, operator: up to 12 s if the other end has just been heard). A scan, a pick or a jump starts only while nothing else runs; the jump needs the link up with the key on both ends. 2026-11-26: a second command, MODE (D39). |
| D33 | 2026-11-22 (operator): **the retry limit A/B with FEC.** D21's retry limit 16 is re-tested at 5–7 against 16, both ends, on each adapter, with venc FEC on, judged on FEC failed blocks, control and tunnel loss, and RC delay; the operator rules on the numbers. `--retry N` (1–16) runs it; arms in `BENCH.md` 2026-11-22 "D33". **Ruled 2026-11-22 (operator): 7.** With FEC on, 6 against 16 cost frames only on the lossiest pairing (ch 100, RTL8812CU ground: 38 lost, 34 rebuilt by FEC); RC, ping and the tunnel did not move. 7 itself was not run. |
| D34 | 2026-11-22 (operator): **a receipt says whose key its sender holds.** Its last 3 bytes carry a key check, the low 24 bits of SipHash-2-4 under the PSK over the sender's control nonce (WIRE §5). A ground holding a key can tell from a scan, or while it listens without transmitting, whether a camera holds the same key (`km` on `/scan` hits and `/live`: `ours`, `other`, `none`, `unknown`), so an application can prefer control when the keys match and stay video-only when they do not. Control, RC and a jump are not aired to a peer whose check says another key (it would only drop them); they expire in the queue, as with a peer without a key. A build that sends no check is taken on trust. 24 bits over a nonce reveal nothing usable about a key drawn at random (README: 16 bytes from `/dev/urandom`); a guessable key could be tested against it offline, as against any tag. |
| D35 | 2026-11-23 (operator): **a ground may run one more adapter as an ear** (`now_link --ear`). It is on the link's channel and only receives: it never transmits or ACKs (no ACK responder, so D24's `own_addr_only` does not apply to it). Its frames pass the same receiver rules (WIRE §7), so the frame counter removes copies; `highest`, `unique` and `retried` count either adapter, while `heard` (so `heard_ago`, and link up) counts only the adapter that ACKs. The first copy wins and nothing waits for the other adapter, with one exception: FEC closes a frame at its L only once the ACKing adapter has reached L's counter, whose retries may still fill a gap. With an ear, a video counter below `highest` that neither adapter heard is delivered at once (WIRE §7.6), so the FEC gap fills without waiting for parity. The ear follows every retune. Ground only. One per-ear statistic, `ear_only` (counters only the ear heard), is kept as the proof the ear contributes. (Amended 2026-12-26, operator: a second exception. Without parity, video behind a gap waits up to 5 ms for the other adapter's copy, so that it goes out in order: §7, `kEarHoldUs`. What D3 passes untouched keeps its bytes then, not always its order.) |
| D36 | 2026-11-23 (operator): **a camera reports its link to the OSD.** Each second the camera's `now_link` sends its health verdict's reasons, the mean RSSI of what it heard from the ground and the home channel to `127.0.0.1:14654` (WIRE §12), where `wbn_rc --osd` draws them beside the ground's own figures. A push, not a poll of `/live`: one datagram, no HTTP client in the RC daemon. No flag, so an older service script never hands an older binary an unknown option; nobody listening costs one datagram a second. It only reports (D2). |
| D37 | 2026-11-24 (operator): **camera video holds instead of dropping.** When the radio cannot keep up, the encoder slows: the reader (the sender since D42) stops reading the video socket while the video queue holds 4 datagrams, the backlog waits in that socket, made 48 deep (about 65 ms at 8 Mbit/s), and venc's send then blocks or times out. venc's `outgoing.allowUnixEncoderStall` picks the mode, on the camera's settings page: on, the encoder stalls and drops whole frames before encoding (**Stall drain FPS decimation**: fewer fps, no damaged frames); off, venc waits up to 2 ms per datagram and drops the rest of the frame on a timeout (**Frame drop on stall**: most waits end in time, so fps still falls, and cut frames are damaged). Bench: BENCH.md, 2026-11-24 (before: 45 % of frames damaged; stall: none). Amends D5 (video does not drop its oldest), D21 (host video deadline 200 ms) and §7 (the video socket's depth). Control keeps D5. On a chip whose FIFO outlasts its 68 ms lifetime the send rarely blocks, and the chip expires instead; the hold then never engages. |
| D38 | 2026-11-24 (operator): **the ground can run inside an app (Android first).** `now_link_run(argc, argv, stop)` (`include/now/now_link.h`) is the link as a call that returns and runs again; the program is a thin `main()` around it. `--adapter fd:N` (and `--ear fd:M`) takes an open usbfs fd, as Android's UsbManager hands it over: no device discovery, no USB reset (it would orphan the fd). `--tun-udp PORT` is the ground's tunnel without wbn0 or root: a datagram to 127.0.0.1:PORT goes to the camera's port 14550 as wbn0 would carry it (same MTU, caps and RC slot), and the camera's 14550 traffic comes back. Only the first local sender's port is served for the run, so another app cannot take over RC once the link app has sent; the link app sends first and keeps one socket for the run. UDP only: TCP to the camera still needs `--tun`. A wedged chip still ends the process (§5.5): an app runs the link in a process of its own. `--http-local` puts the health page (with its scan, pick and jump) on 127.0.0.1 only, for a link inside an app on a phone that joins other networks; the camera and the desktop ground keep it on every address. |
| D39 | 2026-11-26 (operator): **a second throughput mode, 12 Mbit/s, switched live.** The link has two modes: 8 Mbit/s, today's and the default, and 12 Mbit/s. A mode is a cap and its video floor, the slowest rate that carries the cap: MCS2 for 8, MCS3 for 12. Video goes at the home rate, never below the floor, and at the floor while blind (D23). Receipts, control, the RC slot, the retry limit, the tunnel caps and the radio mode (20 MHz, long GI) are the same in both. The camera holds the mode: it keeps it in its state directory (file `cap`), says it in every link header (WIRE §3) and states its cap (§6). The ground changes it with a second link command, MODE (WIRE §4), from the health page (`POST /mode?kbps=`), under a jump's conditions; the camera uses it from its next frame on, with no retune and no restart. The camera's settings page can set it too, live (D43). Each mode has a standard datagram, 1400 bytes for 8 and 2200 for 12, and its air is counted with it (§3); the link does not set the size, `wbn_venc` holds venc's (D40). Amends D14 (the cap), D6 and D15 (a home rate of MCS2 is sent at MCS3 in the 12 mode), D23 (blind video at MCS3 there) and D32 (two commands). Not benched as a mode: §3's figures for it come from cell 2's saturated rates (§9; BENCH.md, the 12 mode's cells). 2026-12-04: the video rate is the mode's, no home rate (D45). |
| D40 | 2026-11-26 (operator): **waybeam_venc gets an adaptor, `wbn_venc`.** A separate process on the camera (D4, D8) reads the capacity statement and sets venc through venc's HTTP API; `now_link` only sends the statement and knows nothing of venc (D3). A camera's `now_link` always sends it to the abstract socket `@now-stmt`, with no flag, as it sends D36's report: nobody listening costs one datagram every 100 ms. The adaptor owns venc's `video0.bitrate`: the link's cap, from the first statement that gives one (venc counts its FEC parity inside that figure, so the cap is what goes on the air). Before that, a camera that boots blind runs at venc's own saved bitrate (operator, 2026-11-27: the adaptor does not read the stored mode). It holds venc's `outgoing.maxPayloadSize` at the mode's standard datagram, 1400 bytes in the 8 mode and 2200 in the 12 mode (operator, 2026-11-27): each mode's air is counted with its size, so a value set elsewhere must not stand and break the link (amends D27 for such a camera). When asked (`FEC=auto`), venc's FEC follows the link: on while it is down, where blind video has no retries, and off once it has been up 10 s without a break, so a link that flaps faster keeps FEC on. `FEC=keep` was the default until BENCH cell B3 showed `auto` working; `auto` is the default since (operator, 2026-11-27). That is a second thing that adapts by itself (D2), outside the link: the link still acts on nothing. Known and accepted: the second before the link is declared down has neither working retries nor parity. Amends D4 ("waybeam_venc needs none"). §14. 2026-12-05 (operator): **the adaptor restarts a venc that died**, on every venc backend. venc restarts itself in a new process for a sensor-mode pin (D44), and nothing watches that process: on the CV610 it can die right after its first frame (an SDK fault in the audio encoder, about 2 in 30 restarts), and a range-mode switch on 2026-12-05 left a camera without video while its link stayed up. While venc does not answer, `wbn_venc` starts it with its init script (`S95waybeam start`) once no venc process (`waybeam`, `waybeam-resp`, `waybeam-wd`) has run for 5 s, if venc should be running: its pidfile is there (the CV610's start writes it and its stop removes it, so a stop is not a death), or the watchdog started venc and it has not answered since (a failed start removes the pidfile), or `wbn_venc` itself restarted venc less than 60 s before and has never seen a pidfile (Star6E and Maruko init scripts before venc 0.96.10 write none; with a pidfile, a stop just after a restart stays a stop). At most one start every 30 s, and three until venc answers again; venc's log's last 64 KB are kept in `<log>.died` before the first. It never kills: a venc that runs but does not answer is left alone. |
| D41 | 2026-11-27 (operator): **USB TX packing, `--usb-agg on|off`, on by default for a camera on an RTL8733B** (operator, after BENCH B4). The sender hands devourer up to 3 video frames that are already queued in one call, and devourer packs them into one USB bulk transfer (`send_packets`, `usb_agg_max` 3): one submission instead of three, the camera's main per-frame cost (~250 µs on the CV610). It never waits for a frame to fill a transfer; a batch ends at the first frame that is not video. It is transport only, not A-MPDU: each frame keeps its own descriptor (D20, D21, D25), preamble, contention and ACK. Only on chips whose packed frames were shown to air once each (RTL8733B and RTL8822E, devourer#400; RTL8822B); `on` is refused on any other, the RTL8822C included (never tried on air), and a ground ignores it. The default is decided before devourer makes the device, which is when the setting is fixed, and only the RTL8733B is known then (by its USB ID; the others by a chip register devourer reads inside): a camera on an 8812BU or EU takes `--usb-agg on`. |
| D42 | 2026-11-28 (operator, after BENCH B5): **the sender reads venc's video socket itself**, before each pop, while the video queue has room; the reader keeps control and the tunnel. The rule of D37 is unchanged: a full queue (4 datagrams) leaves the rest in the kernel, and the times the socket was emptied (`in.drains`, the `host_drops` rule) are counted as before. The time held (`in.held_ms`) now runs from a look that ends full to the next look, which follows the send, where it ended at the sender's pop: B7 reads 20–23 ms/s against main's 16–18. What goes is the hand-off between two threads: the reader woke for every datagram venc sent and the sender woke it again for room (an eventfd), so a datagram cost two context switches. An idle sender now sleeps on venc's socket and one wake eventfd (pushes by the reader, receipts, announces, stop). B5, 8 mode, four interleaved pairs: `now_link` 404–419 ms/s of CPU against 504–509, venc's context switches halved (~1345/s to ~714/s, venc −19 ms/s), USB transfers carry 1.82 frames against 1.47 (frames gather while a send runs), with the control RTT and damaged frames within the base arms'. |
| D43 | 2026-11-28 (operator): **the link mode and the TX power change live, without a restart.** `now_link`'s health HTTP (D25) takes `POST /txpwr?qdb=N` on either end (−127..0; devourer's `SetTxPowerOffsetQdb`, under the TX lock; the reply is the applied qdB) and, on a camera, `POST /mode?kbps=N` (the camera's own mode from its next frame, kept in `cap` as a ground MODE is, D39; the ground follows its headers). A camera's HTTP listens on every address with no Origin check, so it takes these only from 127.0.0.1: from its settings CGI, which keeps its own checks, saves the value as before (`state/cap`, `now_link.conf`) and restarts the link only when `now_link` does not answer (an older one). The ground keeps its POSTs as they are, and `/txpwr` joins them. Amends D19 (one level, now changeable live) and D39. |
| D44 | 2026-11-28 (operator): **a third throughput mode, the range mode: 4 Mbit/s, everything one rate slower.** In it video goes at MCS1 whatever the home rate, blind too; receipts, control and the link commands at MCS1; the RC slot at MCS0. Its standard datagram is 900 bytes, and with `FEC="auto"` venc's FEC stays on whatever the hold-off (about 10 datagrams a frame for FEC at 4 Mbit/s needs a lower frame rate). `wbn_venc` holds venc to 50 fps while it is on: on the CV610 it pins the sensor mode that runs 50 (venc 0.94.0, IMX662 mode 6: the 100 fps setup stretched, frame end about 10 ms) through venc's `/api/v1/set`, a venc restart of about 3 s, after the live fields. venc's own `sensor.mode` (-1: venc picks) is kept in `state/venc_mode` before the pin and put back after the mode, from any start; without that file `wbn_venc` never touches the sensor mode. A mode's rates are now its own (`kModes`: a floor for receipts and control, RC one below, and the video rates): a camera's are its own mode's, a ground's the mode in its camera's last link header (WIRE §3), mode 0's before one or for an index it does not know. The capacity statement states the mode's cap while the link is down too, so a camera switched or booted into the range mode while down sets venc at once (operator, 2026-11-28); in every mode `wbn_venc` now sets the bitrate while down. The 8 and 12 modes are unchanged on the air. Both ends need it: an older ground cannot choose the mode, and keeps its receipts at MCS2 and RC at MCS1. Amends D7 (the cap while down), D15, D16 and D32 (the rates are the mode's), D23 (blind video at MCS1 there), D28 (the unsigned mode byte now sets a ground's rates; a forged one moves them only until the camera's next frame) and D39 (three modes). 2026-12-13 (operator): **the SSC338Q is held to 50 fps too.** On a sensor mode whose rate is a range holding 50 as an exact divisor of its top (Star6E: the IMX335's mode 3, 3..100), `wbn_venc` sets venc's `video0.fps` to 50 through `/api/v1/live/set` after the mode; venc 0.96.31 drops every other sensor frame (its log: bind 100:50) without a restart, and does not save a live set, so a venc restart brings its own rate back. venc's own `video0.fps` is kept in `state/venc_fps` before the set and put back after the mode, from any start, as `state/venc_mode`. venc's own pick of such a mode (`sensor.mode` -1) is left unpinned: a pin there would only restart venc. A fixed-rate mode (the CV610's 50..50) is the sensor's rate and its `video0.fps` is never written. A persisting `/api/v1/set` saves venc's whole running config, a live 50 included, so `wbn_venc` puts the kept rate back before any sensor-mode set of its own; one from elsewhere (venc's WebUI) during the range mode saves 50 as venc's rate. 2026-12-14 (operator): **that saved 50 is put right.** venc's next start picks its mode from it (.119: mode 1, 3..60, where 50 is no divisor) and `wbn_venc` then pinned that mode, leaving the camera at 60 fps on the full 2560x1920 readout until someone set the mode back. Now, when venc picks its own mode (`sensor.mode` -1) at 50, on a mode the hold cannot take, with another rate in `state/venc_fps`, `wbn_venc` saves that rate back (`/api/v1/set?video0.fps=`, a live field: no restart) and restarts venc (`/api/v1/restart`), so venc picks again from its own rate and the hold follows; it never pins over that pick. The restart stays owed until venc answers it (a reload can drop the answer), and for 5 s after its answer venc's running mode is not trusted (it can still report the old one; Star6E rebuilds in about 0.5 s, a respawn takes about 3 s), so a sync then waits instead of pinning, however soon a statement forces it; a mode the hold cannot take after that is venc's own pick and gets the pin as before. The check runs out of the range mode too while `state/venc_fps` is there, so leaving right after such a set does not leave venc on mode 1. On .119 (venc 0.96.31, two restart-class `record.fps` sets): each logged the save-back, ran mode 3 at 100 fps about 6 s after the set and at 50 by 14 s (sidecar 50.16 fps, no gaps), with `video0.fps` 100 and `sensor.mode` -1 on disk; the old `wbn_venc` stayed on mode 1. On .119: 100 to 50 fps within 1 s of the range mode, held through a `wbn_venc` restart, 100 back within 1 s of leaving, no venc restart (sidecar frame count). 2026-12-04: the video rate is the mode's, no home rate (D45). 2026-12-13 (operator): the range mode's datagram follows venc's FEC parity percent as auto's does (D46's amendment of the same day): cap / 50 / 8 × 1.25 / (12 (1 + p)) bytes, 700 to 3780, so 833 at venc's default 25 % (it was 900), and a frame stays 12 video datagrams with parity on top. Counterpart: at 25 % the frame's datagrams are the same as with 900 bytes (venc cuts each 1333-byte slice in two either way), but a slice may now grow 25 % before it is cut in three, where 900 bytes allowed 35 %; the air estimate in §3 was for 900-byte datagrams, and a higher percent's smaller datagrams are not measured. |
| D45 | 2026-12-04 (operator): **the video rate is the mode's, not a setting.** There is no home rate to choose and no `--home`: each throughput mode carries its own video rate, MCS4 in the 8 and 12 Mbit/s modes and MCS1 in the range mode, as the links ran before (the shipped camera configuration sets no `--home`, so a camera sent MCS4; a bench run that set `--home 2` now sends the mode's rate). `--home N` is still accepted and ignored, with a warning, so an older configuration still starts. Blind video stays at the mode's video floor (D23), receipts and control at its floor (D16). A ground sends no video, so a rate set on a ground never reached the air; the ground app's rate setting goes with it. A different rate is a new mode, appended to the table, never a second knob. Amends D6, D15, D39, D44. |
| D46 | 2026-12-07 (operator, issue #87): **a fourth mode, auto: the camera picks its video rate and cap from its own receipts.** The 8, 12 and 4 Mbit/s modes stay exactly as they are; auto is mode 3 on the wire (WIRE §3), set as any mode is (`POST /mode?kbps=auto`, the MODE command, `cap` holding the word `auto`, never a rung). It walks five rungs where the MCS and the bitrate rise together, 18 Mbit/s the top: MCS1 at 4000 kbit/s, MCS2 at 6000, MCS3 at 8000, MCS4 at 12 000, MCS5 at 18 000 (`now_rungs`, `include/now/statement.h`). The bitrate moves only in rung steps. Receipts, control, the link commands and blind video go at MCS1 on every rung and the RC slot at MCS0, as in the range mode, so the ground never follows a step. The statement carries the rung's cap and, from statement version 2 (WIRE §9), the mode, and `wbn_venc` holds venc to the rung's datagram, 12 a frame at 50 fps (833, 1250, 1667, 2500 and 3750 bytes; venc's FEC parity counts inside the bitrate), with FEC on (with `FEC="auto"`) and the 50 fps hold (the CV610's sensor-mode pin, the SSC338Q's live `video0.fps`; D44) for the whole of auto, as in the range mode. The rule (`src/auto_rule.h`) runs inside the camera's `now_link`, a pure header fed with its receipts' judgements in windows of at least 250 ms (closed on the 100 ms statement tick, so about 300 ms): one rung down at once when a window's loss passes 1 % or its retry share 8 %, to the lowest when they pass 10 % or 50 %, the window after a step down not judged (its receipts still count frames sent at the old rate); a window of fewer than 50 judged frames neither clean nor bad; up after 2 s of clean windows (no loss over 1 %, at most 6 % retried; between 6 and 8 % holds the rung and the clean run starts again) in two halves: a probe first, video at the next rung's MCS on this rung's cap and datagram, then after three windows each with nothing lost and at most 3 % retried the next rung's cap; a probe that fails, or an up-step that fails within 2 s, doubles that hold-off up to 10 s (any other step down, and the link going down, put it back to 2 s); the lowest rung while the link is down, since blind video at MCS1 carries only that rung's cap. The core stays fixed-rate: the link's rung is set from outside, as its mode is. The retry band and the rung edges are checked by BENCH A4 against the fade band (#87). 2026-12-07, later (operator): a climb every 2 s (it was 5: too slow to reach the top rung), the retry band 6 to 8 % (it was one 10 % line), and the ground shows the climb: a camera's DATA frames carry its rung and probe in the link header's flags (WIRE §3), which a ground reports (`/live` `rung`, `probe`) and does not follow. Then, after an independent review: the probe (the MCS a short while ahead of the bitrate on a climb, so real video tries the next rate at about two thirds of the airtime before the cap follows; a failed probe stays on its rung), the severe drop to the lowest rung (also when frames are handed to the radio and fewer than half come back judged while the receipts keep coming), the minimum sample, the window after a step up judged, and a hold-off of at most 10 s (it was 60: flights last 3 to 6 minutes). Then, after two more reviews: a probe whose window is severe already ends on the next 100 ms tick, and a link going down ends the window at once; a bad window on the lowest rung leaves the hold-off; a ground with an ear counts `retried` from its acknowledging adapter only (WIRE §7), so the ear cannot hide retries from the rule. 2026-12-13 (operator), after three more independent reviews: **a fast return after a blip.** After a drop of two rungs or more (severe, or the link going down) the camera remembers the rung that had held (an up-step still within its 2 s probation has not; the one below it is remembered) and climbs back to it with one clean window (250 ms) before each probe instead of the hold-off. The probe and its gate are unchanged; the return's up-steps have no probation (those rungs held before the blip), and a failed return probe does not double the hold-off (the fade outlasted it). The return ends at that rung, on a one-rung step down (the link going down from rung 2 too), on a failed probe, or 10 s after the latest blip; on the lowest rung nothing steps, so it stays there unless a probe ends. A return that ended early remembers the rung it ended on, and a blip within 10 s of the last one remembers at most one rung below the rung remembered then, so a rung that keeps collapsing is not returned to at speed and a chain of blips ends at none. A return probe still running when the return lapses fails as an ordinary probe. The settle stays a whole window after every step down and probe. The camera's `rung` line gives each step's reason and window (`why`, the counts, `holdoff_ms`, `return`). Considered and left out: a two-rung tier (loss over 3 %, retry over 25 %) until those lines show windows that need it, and ending the settle early by frame counter (at most 250 ms sooner, after a failed probe only, for a window restart from the receipt thread). BENCH A3, with a 5→1 arm and a link-down arm, checks the return. Amends D2, D14 (6000 and 18 000 caps, in auto only), D16 and D44 (MCS1 in auto), D45 (a mode whose rate moves) and §10. Measured before the ruling: BENCH 2026-12-06 #87 A1 (every rung at most 50.7 % of the air on the 8812BU) and A2 (the top two rungs on the CV610: no frame damaged, control p99 9.2–9.9 ms). 2026-12-13 (operator): the rung's datagram follows venc's FEC parity percent (venc `outgoing.fecPercent`, from venc 0.96.24), so a frame stays 12 video datagrams at any percent: each of venc's 6 slices in two with a quarter to spare, cap / 50 / 8 × 1.25 / (12 (1 + p)) bytes with p the percent (0 with FEC off), never under 700 bytes (below that a datagram's fixed air cost outweighs its bytes) or over 3780 (venc's largest with FEC on). The sizes above are p = 25 %, venc's default, and a venc without the setting counts as 25 %. Parity goes on top: 12 + 12p datagrams a frame, 15 at 25 % (the range mode, whose slices are cut in two the same way, measured 14.3: BENCH 2026-11-28). `wbn_venc` reads the percent from venc and follows a change at its next read-back. Counterpart: A1's air was measured at the 25 % sizes; a higher percent sends smaller datagrams, more fixed air per byte and more datagrams for the camera to hand over (700 bytes at 60 % on the lowest rung), and none of that is measured yet. 2026-12-15 (operator): **two autos, AUTO 50 and AUTO 100, both link modes**, switched from the ground like any mode; the static modes stay for forcing a rate. AUTO 50 is mode 3 as above. AUTO 100 is mode 4 on the wire (WIRE §3), `auto100` in `cap` and on `/mode`: the same rule and rungs, at first with rungs 2 to 5 only (no MCS1 rung) and blind video at MCS2 (amended at the end of this entry), venc held at 100 fps the way AUTO 50 holds 50 (the CV610's 100 fps sensor mode, IMX662 mode 3, pinned; on Star6E a live `video0.fps` of 100), and `wbn_venc`'s datagram sized for 6 video datagrams a 100 fps frame, AUTO 50's 600 a second (1175, 1566, 2350 and 3524 bytes on rungs 2 to 5 at 33 % parity; operator 2026-12-15 after the Deck walk, where 10 a frame, 1415 datagrams a second on rung 2, filled the air with resends at about −84 dBm until venc's socket stalled). **No rung of either auto may need more than about 1000 datagrams a second, parity included** (operator, 2026-12-15: 1000 to 1200; above it the air slots go and the camera works hard; `kVencMaxDatagramsPerS`, held on every rung by `tests/venc_test.cpp` with venc's packing of one slice per datagram or more): AUTO 50 and AUTO 100 both run about 750 to 800. Receipts, control and the link commands at MCS1 and the RC slot at MCS0, as in AUTO 50. A switch between the two autos starts the new one on its lowest rung; on CV610 it moves the sensor-mode pin, a venc restart (a few seconds without video), on Star6E it is a live write. A camera with no stored mode starts in AUTO 50 (it started in the 8 Mbit/s mode; amends D39). This replaces the 2026-12-14 ruling that made 100 fps a camera setting (`AUTO_FPS`, `--auto-fps`, `--auto-floor`, #103's first form); the 2026-12-14 shape stands: rungs from MCS2, blind at MCS2, 10 datagrams a frame. Measured before the ruling: BENCH 2026-12-14 (auto at 100 fps, CV610, rungs 2 to 5). Later the same day (operator): **AUTO 100 runs venc's FEC parity at 33 %** (`outgoing.fecPercent`; `wbn_venc` keeps venc's own in `state/venc_fec_pct` and puts it back when AUTO 100 ends; AUTO 50 keeps venc's own), so a 100 fps frame carries about 2 parity datagrams where venc's default 25 % gives 1.5 (at 10 a frame it was 3 against 2.3; BENCH 2026-12-14 measured 26 to 34 damaged frames a minute at 3 % synthetic loss at 25 %, against AUTO 50's 6 to 12; a per-frame RS model that reproduces those gives 3.8 at 33 %, not measured); the datagram is sized for that parity (705, 940, 1410 and 2115 bytes on rungs 2 to 5); the video gets 0.75 of the cap instead of 0.8. The rule's step-down thresholds are AUTO 50's; the few seconds without video on a CV610 switch between the autos are accepted. Counterpart: the camera hands over about 1400 datagrams a second against 820, more at 33 %, and no 100 fps arm at 33 % is measured on air yet. 2026-12-15, later still (operator, on trial before a walk): **AUTO 100 has the MCS1 rung too**: all five rungs as AUTO 50, blind video at MCS1; its datagram on rung 1 is 783 bytes at 33 %. The rung was left out on 2026-12-14 because 10 to 12 datagrams a frame made its datagram 417 bytes, under venc's 576; at 6 a frame that reason is gone. The aim is a stream that keeps running at the edge, not more protection: on the walks AUTO 50 held rung 1 to about −89 dBm where AUTO 100 stalled on rung 2 at about −84. Measured near field (CV610 .142 → RTL8812BU, `bench/logs/2026-12-15-auto100-rungs/eth/r1/`): rung 1 held sends 935 datagrams a second with 3 resent, venc held 14 ms a second, nothing expired, no frame more than 10 ms late at the ground; blind video goes at MCS1 on the 4000 cap; the climb from rung 1 reaches rung 5 in 11 s. Not walked yet. A ground built before reads rung 1 as it does in AUTO 50. 2026-12-15, evening (operator): **mode 4 is AUTO 60, not AUTO 100**: the two autos are AUTO 50 and AUTO 60, and `auto60` replaces `auto100` in `cap` and on `/mode` (no build with the old name was released; a stored `auto100` reads as no mode, so AUTO 50). What goes is the 100 fps hold and the sizes above. What stays: mode 4 on the wire, all five rungs, blind video at MCS1, 33 % parity, 6 video datagrams a frame (one for each of venc's slices), the 1000 a second budget. The reason is the air, recorded as IQ with a second RTL8812BU (`bench/logs/2026-12-15-auto100-rungs/eth/iq/`, CV610 .142, near field): each airing costs about 0.34 ms beside its bytes (the frame, 17 µs, a 46 µs ACK, then 238 to 270 µs before the camera's next frame), so at 100 fps and 6 a frame the link held 68 to 76 % of the air and a frame's 10 ms had 2.4 to 3.2 ms free, less than the 4.2 ms of one datagram's seven resends: any retry chain delayed the next frame. AUTO 50, recorded the same way, holds 63 % and has 7.3 ms of its 20 free. At 60 fps and 6 a frame the datagram is 1305, 1958 and 2611 bytes on rungs 1 to 3 and venc's largest, 3780, on rungs 4 and 5 (a rung 5 slice then takes two). Measured 2026-12-16 on CV610 .142, each rung held, near field (−32 dBm, RTL8812BU ground; `bench/logs/2026-12-15-auto100-rungs/eth/a60/`): 60.00 fps; 498 to 523 video and parity datagrams a second on rungs 1 to 4 and 859 on rung 5, before audio's 50; by IQ the link holds 51 to 57 % of the air on rungs 1 to 4 with 7.1 to 8.0 ms of a frame's 16.7 free (median; 5.9 to 6.6 at the tenth percentile), where one datagram's seven resends take 6.3 ms; rung 5 holds 70 % with 4.9 ms free against 5.2 ms for the seven, so it is the one rung without that room; no FEC block failed. venc is held at 60 fps: on CV610 the IMX662's mode 1 (1080p60), pinned; on Star6E, where venc runs the sensor at a mode's top rate and drops frames, the IMX335's mode 1 (2560x1920, top 60; operator), pinned, with a live `video0.fps` of 60, since 60 from mode 3's top of 100 would come 10, 20, 20 ms apart. So a switch between the autos is a venc restart on both boards, and on Star6E a change of view. The 50 fps hold itself never changes the capture size (D44): from AUTO 60's pin, whose capture size has no 50 fps mode on the IMX335, it puts venc's own mode back and holds 50 on that (a pin whose size had one would keep that size; no sensor in use has). On Star6E .119 (2026-12-16) the switch each way settled within 3 s: AUTO 60 on mode 1 at 60.08 fps, frames 15.9 to 17.4 ms apart, venc's saved config still at its own 100 fps and 25 %; back in AUTO 50, venc's own mode and 50 live. Not walked, and no fade or busy channel tried. |
| D47 | 2026-12-16 (operator, after the IQ benches): **the camera's access to the air is a setting: `--aifs US`, `--cw N`, `--fast-edca N`**, each unset = the chip's own (on a camera they have defaults since that evening: the end of this row). Recorded as IQ, every airing ended with 238 to 270 µs of silence before the camera's next queued frame: the chip's Fast EDCA packet threshold (register 0x144C, 6 from its MAC init) makes it wait about 250 µs for more frames, to fill an A-MPDU this link never sends. At about 1000 airings a second that is a quarter of the air (§5.2). `--fast-edca 0` removes the wait; `--cw` is the data queue's contention window in slots (15 with fast retry, D20), `--aifs` its AIFS in µs (43). Measured on the CV610's RTL8733BU and the Star6E's RTL8812EU, AUTO 60, rung held, a stock RTL8812BU ground (`bench/logs/2026-12-15-auto100-rungs/eth/a60*/`), gap from the end of the ACK to the next frame: stock 248 to 256 µs; `--fast-edca 0 --cw 3` 61 to 62; `--fast-edca 0 --cw 0 --aifs 34` 35 to 36. On rung 5 (about 900 datagrams a second of 3780 bytes) the link held 63 to 65 % of the air stock and 50 to 52 % with either, so a frame's 16.7 ms had 7.8 to 8.5 ms free where stock had 6.0 to 6.3. **The setting to use is all three, `--fast-edca 0 --cw 0 --aifs 34`** (operator): the camera then starts 9 µs before a ground at its own AIFS of 43 can, so the two never start together, and the ground's receipts were lost no more often than stock (8 to 48 a run against 8 to 37). A window of 3 at the ground's AIFS lost them two to five times as often on the RTL8812EU (66 to 100 a run): not for use. What it costs: with a window of 0 the camera never backs off, so it is for a channel the link owns; two cameras set alike on one channel would collide on every frame, and any other station there gets the air only while the camera's queue is empty, the ground's uplink included (at rung 5 its receipts still came at 37 to 39 a second, longest gap 52 to 102 ms against 50 to 98 stock). The ground keeps the chip's own window and wait: `now_link` refuses `--cw` and `--fast-edca` with `--role 1` (a ground with a window of 0 at the camera's AIFS lost a third or more of the receipts on an RTL8812BU bench). It takes `--aifs`, for range (below). The flags go in `now_link.conf`'s `ARGS`; `now_link` refuses one that was asked for on a chip that does not apply them (`AdapterCaps::tx_be_fast_retry_ok`: the RTL8812AU does not; the MT7612U, a ground only, takes `--aifs`, below). They are devourer's `tx.be_aifs_us`, `be_cw` and `be_fast_edca_th`, which the vendored tree gets with the bump that follows the upstream change (`third_party/README.md`). With the flags themselves (no bench build; `eth/d47/`): CV610 at rung 5, gap 256 to 36 µs, air held 65 to 51 %; Star6E at rung 4, 248 to 35 µs, 51 to 40 %, with 38 receipts lost in 22 s against 17 and 22 stock. Each arm was one run of 13 to 22 s, near field, on a clear channel; no fade, no busy channel and no walk yet. **Range (2026-12-16, operator):** the 9 µs by which the camera leads the ground is all the margin there is, and a radio round trip takes 6.7 µs a km out of it. Emulated near field by shortening the ground's AIFS instead (CV610 camera at the setting, RTL8812CU ground, `eth/d47/range/`, 18 s an arm): with the ground at 43 the camera lost 2.0 to 2.5 % of its receipts, as stock against stock (1.8 to 2.2 %); at 42 and 41, 1.7 and 2.1 % in one run and 9 and 16 % in another with the top rung held; at 40, 15 and 27 %; at 36 and 34, 17 to 20 %, on the top rung up to 56 %, with 5 % of video sent again and the rule stuck on the first rung. So against a stock ground the setting has nothing to spend on distance: **a ground flown with it sets its range, `--range-km N`, which makes its `--aifs` 43 and 7 more for each km** (113 for 10 km; `--range-km` 2026-12-23, operator). At 52 and 110 no more receipts were lost (0.7 to 2.2 %) and the camera's air was the same (36 µs after an ACK, 51 % held on rung 5). A long AIFS at the ground costs a camera on stock settings nothing either, up to a point: on rung 5 it lost 1.2 to 2.6 % of the receipts with the ground at 110 to 220 (4.3 % stock against stock in that run), then 12 % at 240 and 23 % at 255, where the ground's wait meets the stock camera's own 250 µs. So a ground stays at 220 or under; now-studio's range setting stops at 20 km (183) and is 15 km (148) unless set (its D8). An RTL8812AU ground is refused the flag and has no such remedy. **An MT7612U ground takes `--aifs` too** (2026-12-16, operator; measured with the other session): devourer never wrote that chip's access register, so it ran at 2 slots (34 µs), the camera's own AIFS, and lost 2.0 to 6.8 % of the camera's receipts against the setting (3 runs, rung 5). The flag reaches it in whole slots, rounded up, 151 µs at most (so 15 km): at 43 it lost 0.5 to 1.8 % (3 runs; against a camera at 25, sixteen 26 s arms could not tell 43 from its own 34: either gave 1 to 3 % or 5 to 8 %, BENCH 2026-12-18), at 52 0.2 and 0.5 %, at 148 0.0 to 0.8 % (3), and against a stock camera 0.5 and 3.2 % at 148 beside 1.2 and 3.0 % at its own (`eth/d47/ack/`, each arm 13 s; a run that short samples few phases of the receipts against the frames, so single figures move by a point or two). Emulated, not flown: a shorter AIFS at the ground is a distance only while the ground still starts after the camera; past that the camera here heard the ground at once and waited (at 27 nothing more was lost), where a far one would not. **The camera's AIFS is 25, not 34** (2026-12-16 evening, operator, on the other session's matrix: both cameras, RTL8812BU and MT7612U grounds, 28 s an arm, its data): the setting to use is `--fast-edca 0 --cw 0 --aifs 25`. Frame end to next frame at 34 / 25 / 16 µs: 99 to 100 / 90 to 91 / 81 to 82 µs with an RTL8812BU ground, 101 to 102 / 92 to 93 / 83 to 84 with an MT7612U, the same on rungs 1, 3 and 5; receipts lost 0.1 to 1.2 % at 25 against a ground at 148. 25 is the shortest wait that leaves the 16 µs after a frame, where an ACK goes, to others, and it doubles the camera's lead over a ground at 43 (18 µs, not 9). 16 saves 9 µs more an airing (about 0.8 % of the air on rung 5) and was as clean on those two grounds, but the camera then starts 18 µs after the ground's ACK, which rests on how fast the ground's chip turns back to receive: not shown on the RTL8812CU, RTL8812EU or RTL8733BU as grounds, and it would start over another link's ACKs. An option for a channel the link has to itself, once the ground's chip is measured; not the setting. The ground's rule stays 43 and 7 a km: it covers a camera still at 34, and an MT7612U is at its edge with a lead of 11 µs (3.8 % lost). A camera at 25 against a ground that has no `--aifs` yet: 0.3 % on an RTL8812BU; on an MT7612U (which then starts 38 µs after its ACK) 2.1 and 3.1 % with the Star6E and 0.2 and 0.4 % with the CV610, where 34 lost 3 and 32 %. **A stock RTL8812EU camera loses receipts to a ground with a long AIFS** (2026-12-16; `eth/d47/stock119/`, the Star6E at its own access, rung 5, RTL8812BU ground, 25 s an arm, three runs in different orders): the ground's own 1.8 to 2.4 %; `--aifs` 78 (5 km) 1.9 and 2.6 %; 113 (10 km) 2.6 to 3.2 %; 148 (15 km) 3.7 to 4.2 % (the other session's alternated runs: 4.2 to 6.3 % against 1.3 to 2.7 %), video sent again 0.25 to 0.29 % against 0.15 to 0.20 %, none lost. That chip's own wait after an ACK is 217 to 250 µs, and a receipt that starts at 150 µs is still on the air when it ends. A stock RTL8733BU camera showed none of it up to 220, and either camera with the setting is clean. So the two ends are best updated together: a ground with a range of 10 km or more costs a camera that is still stock and has an RTL8812EU about 1 to 2 points of receipts. Nothing in the link tells the ground the camera's setting. **It is the camera's default** (2026-12-16, operator: "ship it as the default"): `now_link --role 0` runs `--fast-edca 0 --cw 0 --aifs 25` unless told otherwise, each value unless it is given; `--shared-channel` keeps the chip's own access, for a channel another link uses (no backoff is no way to share one). On a chip that does not apply them a camera keeps its own access with a log line (only a value that was asked for is refused), and the `up` line shows what is in effect. A ground's default stays the chip's own; its range is the operator's to give (`--range-km`, or `--aifs` itself; now-studio D8). With the flags left out (`eth/d47/ack/run6`, CV610, rung 5, MT7612U ground at 148): the next frame 27 µs after the ACK, 87 µs from frame end to frame end, 48.3 % of the air held; with `--shared-channel` 254 µs, 314 µs and 62.0 %. The Star6E the same way against an RTL8812BU ground at 148 (`eth/d47/stock119/def1`, counters only, 25 s an arm): receipts lost 0.0 and 0.1 % with the flags left out, 4.1 % with `--shared-channel`; 0.3 % against that ground with no `--aifs`. Camera and ground are released together; the pairs that are half updated were all measured (above) and none loses video. |
| D48 | 2026-12-16 (operator: include the faster ACK; found and checked with the other session): **`--fast-ack`: ACKs of frames at MCS3 and up go at 24 Mbit/s, not 6.** A Realtek chip comes up allowing 1 and 6 Mbit/s for a control response, so every ACK took 45 µs whatever the rung; a sender also waits for an ACK of the length its own set says. With the flag both get 24 Mbit/s as well (devourer's `tx.response_rates` 0x111): on rungs 3 to 5 the ACK is 29 µs and each airing 16 µs shorter (frame end to next frame 96 to 80 µs with D47's setting; air held on rung 5 49.3 to 47.6 %, RTL8733BU camera, RTL8812CU ground, the flags themselves). Rungs 1 and 2 keep the 6 Mbit/s ACK (measured on rung 2): they are where the link is at its edge. **Both ends need it:** on the ground alone the ACK shortens and the camera still waits out the old length, on the camera alone nothing changes; neither lost anything (`eth/d47/rrsr/`, the other session's own pass over the recordings agreed within 1 µs). Off unless given, on either end, because the cost was not measured: a 24 Mbit/s ACK needs about 9 dB more signal than a 6 Mbit/s one, on the way back to the camera, and the bench cannot show that near field. An MT7612U comes up allowing 12 and 24 Mbit/s, which a Realtek camera does not expect (its next frame then came 42 to 46 µs after the ACK, not 36, moving with the rung): `now_link` sets it to this link's set, 1 and 6 without the flag (ACK 45 µs, camera 36 µs after it on every rung) and 24 as well with it (29 µs, 80 µs an airing on rung 5). Not on the RTL8812AU and RTL8812BU (not measured; `now_link` refuses the flag there, `AdapterCaps::tx_response_rates_ok`). Receipts lost and video sent again did not differ by arm (0 to 2.2 % and 0 to 0.16 %). Needs devourer's `tx.response_rates`, which comes with the bump D47 waits for. Not tried: the Star6E, a walk, a weak ground. |
| D49 | 2026-12-17 (operator: build it and trial it, after BENCH 2026-12-17, the return path cut): **a camera's link goes down early when nothing comes back.** By the 1 s rule (§5.5) a camera whose ground fell silent kept its link up for a second, and for that second the chip sent every frame up to eight times to a peer that could not answer: about a quarter of the video arrived, late or broken, where blind video (D23) would have arrived whole. So a camera's link now also reads the chip's TX reports (D25: one frame in 8), every receipt interval, and goes down once 250 ms have passed with neither a receipt nor a frame the chip saw ACKed, if the chip gave up on at least 4 reported frames (the retry limit or the lifetime) since the later of the two (`Sender::kQuietMs`, `kQuietReports`, `include/now/sender.h`). Everything a link-down does follows at once: video blind at the mode's floor, the statement 0, and in auto the lowest rung with the fast return afterwards (D46). Up again as after any down, on a receipt that says `heard_ago` 1 or less. A receipt keeps the link up whatever the reports say (lost ACKs with the video arriving are not a dead return path: resending is right there), and so does one ACKed report. The 1 s rule stands beside it, and alone for a ground, for `--tx-report 0` and for a chip that gives no reports. The two numbers are the session's first guess (§9). Measured (CV610, near field, the acknowledging ground stopped at once, a silent second ground counting): the link down after 0.32 to 0.40 s where it took 1.02 to 1.08, and full-rate video on time again after 0.50 to 0.60 s where it took 1.22 to 1.37. Counterpart: an abrupt cut only, on one camera chip. Against a second camera jamming the return path it did not go down falsely, but that jam was light (2 to 6 % of receipts lost, BENCH 2026-12-18): On a walk with the Steam Deck as ground it held through 100 s at 25 to 74 % of receipts lost; at the far end of a second walk, where the old rule went down too, it went down as often but for shorter, five times of eight for 0.1 to 0.5 s where the old rule would not have (one pass a build by hand, and all of it with a second camera sending blind beside the first, which a later run that day showed to be what took most of the receipts away; BENCH 2026-12-19, both entries). Whether those short spells of blind video help or hurt the picture is not shown. Numbered 49 because 47 and 48 are taken by PR #104. Amends D2 (one more thing the link does by itself), D20 and D23 (when blind starts) and D25 (the reports no longer only report). |
| D50 | 2026-12-23 (operator): **a ground may be view only: `now_link --role 1 --mute` is a supported mode, no longer bench only.** It sends no frame: no ACK to the link's address, no receipt, control, tunnel packet, jump or mode, whatever is fed to it or posted. Its link is never up, since a camera's receipts do not say which ground they hear, and before this a muted ground beside a linked one took the link for its own and obeyed a posted jump on air (BENCH 2026-12-23). Its verdict is what it hears (§7). It is set at start; a change is a restart. On a camera `--mute` stays a bench flag. |
| D51 | 2026-12-23 (operator): **camera settings from the ground, over the link.** Asked for by the operator for a ground app without the tunnel: the camera's TX power, recording and FEC. Two more link commands (WIRE §4): SET, from the ground, one `name=value`, and SETTINGS, from the camera, what is set and what became of the last request. `now_link` carries both as text and knows no name in it (D3); a helper on the camera, `wbn_set`, applies them through the settings page's own CGI, so each check and each store exists once. **A TX power from the ground is a trial:** `now_link` takes it back after 20 s unless the ground keeps it with a second SET, and a lower one at once when the link goes down, except in a jump. The ground app keeps it when its picture has been good for about 10 s: the link being up is no proof, since receipts pass where video does not. Only a kept power is saved. **Limits:** `/set` needs the ground's link up, so a low power kept near home cannot be raised from the ground once the link is lost to it; and any program on the ground's network may use `/set`, as `/mode`, without holding the key. Amends D19 (the power may be set from the ground), D32 ("no other commands") and D39 ("two commands"). |
| D52 | 2026-12-23 (operator, by the OK to merge PR #113; the wording was drafted for them): **a camera's TX power is manual or auto, under a limit.** The operator asked for an automatic TX power like the analog auto gain, at the highest allowed while no receipts come and adjusted from the link while they do, under a limit set on the camera that also caps a manual power from the ground; and, after a first version with holding times and states, for the simple form. **Manual:** the power as set, whatever the link does. **Auto** (`TXPWR_QDB="auto"`): every receipt says how strongly the ground hears the camera (WIRE §5, a byte sent as 0 before). No word, or frames lost: the limit at once; often retried: within a second. Heard weakly: up at once by what is missing. Heard strongly: slowly down (the numbers: §9). It steers by that reading alone, so what a step really does on a chip does not matter. **The limit** (`TXPWR_MAX_QDB`, from the camera's own page only): no power over it from anywhere; without one auto's is the chip's default. Manual stays the default. With an older ground, which says nothing, auto stays at the limit. A manual power too low to reach the ground still cannot be raised from there once the link is lost (D51). Receipts are not authenticated (D29): a forged one can turn the power down to the floor while the real ground's frames still arrive. Amends D19 ("one level") and is a second exception, after D46, to §10's no throttling on feedback. |
| D53 | 2026-12-31 (operator: "LDPC on by default", "for all cameras"; the wording was drafted for them): **a camera's video is LDPC-coded, on every camera adapter that can send it**, by devourer all of them; the RTL8733BU tried near field and on a weak signal, the 8812CU, 8812BU, 8812AU and 8812EU near field only (BENCH 2026-12-31). Blind video too. Video under 300 bytes of MPDU stays BCC, since some short lengths do not arrive in LDPC (BENCH), as do control, RC and receipts: the camera's RTL8733BU could not hear them. A chip that cannot send it goes on in BCC. `--no-ldpc` turns it off, for tests; the apps get no switch. All installations are replaced together, so nothing is done for older grounds. On a weak signal, with the RTL8733BU sending, it gained mostly 1 to 2 dB for the picture (two of ten figures were 2.5 and 2.9, all rough), and nothing for RC, which gave out first on the walk (BENCH 2026-12-31). Every ground must hear LDPC: see D10. |
| D54 | 2026-12-31 (operator): **a sixth mode, 1500 kbit/s on a 10 MHz channel, for range.** Everything goes at MCS0 and venc runs at 30 fps. To and from it both ends change the channel's width together, as in a synced jump, and each keeps it only once the other hears it. The camera keeps it over a restart, and the ground's scan covers all channels at 20 MHz and then at 10. An adapter without 10 MHz does not offer it. RC over the link is not dependable at its edge; the operator steers over a separate radio. D11 stands. How it works: §3; the command: WIRE §4. |

## 3. Radio mode and rates

**One stream, HT rates, 20 MHz, BCC, long GI, on 5 GHz; STBC from a sender
with two TX chains (D26), LDPC for the camera's video (D53).** Nothing is
negotiated. That is the lowest common denominator of the four chips: the
8733BU has one stream, cannot receive LDPC (it can send it: BENCH 2026-12-31)
and has no short GI, and no 40 MHz, VHT, LDPC both ways,
SGI or A-MPDU works on all four (§8). 5 GHz only: the one RTL8812EU board
characterised could not be decoded when transmitting on 2.4 GHz.

**Video goes at the mode's video rate, MCS4 in the 8 and 12 Mbit/s modes**
(D6, D15, D45), while the link is up; blind video, while it is down, at MCS2 (D23). Receipts and control go at MCS2 (D16). Every rate in the list carries
the 8 Mbit/s cap with room to spare; the 12 Mbit/s mode, below, sends no video under MCS3. Measured saturated, 1400-byte unicast, near
field (`docs/BENCH.md`):

| Rate | Per packet (estimate) | Measured saturated | Air used at 8 Mbit/s |
|---|---|---|---|
| MCS2 | ~0.79 ms | 13.9 Mbit/s (8733BU, 8812BU, 8812EU) | ~56 % |
| MCS3 | ~0.64 ms | 17.4 | ~46 % |
| MCS4 | ~0.49 ms | 23.4 | ~35 % |
| MCS5 | ~0.42 ms | 28.4 | ~30 % |

The video rate is a static trade, like the bitrate and the power: a higher
rate drains a frame faster and uses less air, for less signal margin. It is
the mode's (D45): a different trade is a new mode.

| Video rate | 10 KB frame, sent back to back | Margin given up against MCS2 |
|---|---|---|
| MCS2 | ~6.3 ms | none |
| MCS3 | ~5.1 ms | ~3 dB |
| MCS4 | ~3.9 ms | ~7 dB |
| MCS5 | ~3.4 ms | ~11 dB |

**Three throughput modes** (D39, D44), 8 Mbit/s by default:

| Mode | Cap | Video (D45) | Video floor: blind video |
|---|---|---|---|
| 8 Mbit/s | 8000 kbit/s | MCS4 | MCS2 |
| 12 Mbit/s | 12000 kbit/s | MCS4 | MCS3 |
| 4 Mbit/s range (D44) | 4000 kbit/s | MCS1 | MCS1; receipts and control at MCS1, RC at MCS0 |

Each mode has a standard datagram: 1400 bytes for 8, 2200 for 12, held on
the camera by `wbn_venc` (D40). The range mode's and auto's follow venc's
FEC parity percent: 12 video datagrams a frame at 50 fps, 833 bytes in the
range mode at venc's default 25 % (900 before 2026-12-13; D44, D46). The
range mode's air at MCS1 is measured from one chip (BENCH 2026-12-06, #87
A1: RTL8812BU to an MT7612U, a quiet channel): MCS1 carries 8.6 Mbit/s of
900-byte datagrams, 1193 a second, so 4 Mbit/s with FEC (venc's parity is
inside its bitrate) is 47 % by bytes, and 47.6–47.8 % at 833 bytes (the
same day's rerun). Its 715 datagrams a second average about 700 bytes; with
the fixed cost below that is about 51 %, and at most 60 %. Add about 6 % for
the ground's RC slot at MCS0, under 1 % for receipts, and up to 12 % if the
tunnel runs at its caps (D32). Venc at 50 fps sends 14.3 of those datagrams a frame,
parity included (BENCH, 2026-11-28). Some of each packet's air is fixed cost
(preamble, ACK, backoff), and a 2200-byte datagram spreads it over 1.6
times the payload. Before B1 that cost was estimated at 0.19 ms. BENCH
cell B1 (2026-11-27) measured the 2200-byte column on one sender, the
RTL8812CU, the slowest MCS3 sender of cell 2, and found nearer 0.3 ms
there, so the estimate was optimistic (it gave 77, 61, 44 and 35 % for
MCS2–5 at 2200 bytes). The last column is the other three chips at 1400
bytes, from cell 2's saturated rates above.

| Rate | Air used at 12 Mbit/s: 8812CU, 2200 B (B1) | 8812CU, 1400 B (B1) | Other three, 1400 B (cell 2) |
|---|---|---|---|
| MCS2 | 87 % | 95 % | 86 % |
| MCS3 | 69–73 % | 78–83 % | 69 % |
| MCS4 | 51 % | 60 % | 51 % |
| MCS5 | at most 43 % (sender-bound) | at most 52 % (sender-bound) | 42 % |

MCS2 is over the 70 % of air a listed rate may use at either size, so it is
out of the 12 mode. MCS3 at 2200 bytes is under that line on a quiet
channel: the RTL8733BU, 8812BU and 8812EU each carry 18.3–18.4 Mbit/s
there, 65 % of the air (ch157, no foreign frames). On a channel carrying
other traffic it reaches the line: 67–73 % on ch36 with about 150 foreign
frames a second (the table's 8812CU column), and 16 Mbit/s or less with
400–990. MCS3 stays the 12 mode's floor (operator, 2026-11-27; BENCH
2026-11-27 B1).
On the same pair 2200 bytes carries 12–14 % more than 1400 at MCS3, which
is why the 12 mode has its own size and why the size is held.

The size also sets the camera's work, which goes by the frame: one send
call, one USB transfer and its interrupts, and one ACK for each. Measured
on the CV610 (BENCH 2026-11-27 B2, 720p94, venc FEC on, one run each):

| Arm | Frames/s to the radio | `now_link` CPU | USB interrupts/s | Context switches/s | Air busy |
|---|---|---|---|---|---|
| 8 mode, 1400 B | 1149 | 524 ms/s | 1356 | 9128 | 26 % |
| 12 mode, 2200 B | 1048 | 520 ms/s | 1247 | 8464 | 36 % |
| 12 mode, 1400 B | 1380 | 727 ms/s | 1605 | 11 250 | 37 % |

The frame counts are higher than bytes alone give (680, 714 and 1070)
because venc splits each of its 6 slices a frame evenly and adds FEC
parity. The 12 mode at 2200 bytes costs the camera no more than the 8 mode
at 1400; at 1400 bytes it costs 40 % more `now_link` CPU, and venc's video
waits for the link 710 ms of every second against 110.

**The 10 MHz mode, 1500 kbit/s** (D54). A sixth mode, 5 on the wire: a 10 MHz channel with everything at MCS0, the RC slot
too, and venc's parity inside the cap. Bench: 2026-12-30 and 31.

- **The change of width.** Between two modes of one width nothing changes: the
  camera takes the MODE command at once. To or from this one both ends must retune,
  so it goes as a jump does (`src/jump.h`, D32): the command counts down 500 ms,
  both change width and mode, and each keeps it only once it has heard that the
  other hears it and the link has then held for 2 s (receipts no more than a second
  apart, none saying it has not been heard for a second); else it goes back after 10
  s (up to 12 if such a run has begun). The camera keeps the mode (`cap`), the
  ground the width (`width`). The two can still end on different widths, also on a
  good link: an end stops, restarts or loses its power in the last second before the
  other's decision, or cannot write its state (then on every try). And on a link
  that fades or is barely there. In a model (2026-12-31, 500 runs a row, no radio,
  the camera's early link-down not in it) that is 0 % with the way to the camera
  dead, 0.4 % with 90 % of the frames lost both ways and 43 % with 95 %; 14 % with
  98 % lost on the way to the camera alone, 45 % on the way to the ground alone (10
  % the other way in both); 4 % with 30 % lost and fades of 1.5 s about every 2 s,
  one way at a time. Then a scan finds the camera. A camera that heard none of the
  ten commands stays, and the ground comes back to it after 10 s; the same where a
  camera's adapter has no 10 MHz, for it does not answer. A retune is the whole
  channel set.
- **Without a ground** the camera's own settings page may change the width at
  once; with one linked, or lost less than 5 s ago (a fade), it is refused there,
  for the ground would stay behind.
- **It is kept over a restart,** as every mode: a camera that restarts in the air
  comes back where its ground waits. A view-only ground (`--mute`) takes no part in a
  change and must scan and pick again. A ground finds the camera with the scan, which goes
  through all channels at 20 MHz and then again at 10 (operator, 2026-12-31): 50
  dwells. Occupancy is read in the first pass only.
- **The ground's crystal** follows the camera (devourer's CFO tracking), for at
  10 MHz a pair's offset can be too large to hear anything. devourer takes that
  setting once, at start, so it is on at 20 MHz too, where it moves one step in 2 s.
  Over USB it needs a devourer with OpenIPC/devourer#695 or newer, as the vendored one
  is since 2026-12-31. The camera's crystal stays; an RTL8812BU that was a ground
  before keeps that code until it loses power. A built-in card (PCIe: the Deck's
  RTL8822CE) does not track, for its Bluetooth runs on the same crystal: at 10 MHz
  it stays on the module's own code. Counterparts: the
  tracker counts every OFDM frame it hears, a neighbour's too where the chip lets
  it through; and a scan's 150 ms are too short for the tracker's search, so a
  pair too far apart to hear each other at the ground's present code is not found
  at 10 MHz. No such pair is known among the bench's cards (BENCH 2026-12-31).
- **An adapter without 10 MHz** (MT7612U, MT7921 / MT7922, RTL8821AU) refuses the
  mode, scans one pass and starts at 20 MHz whatever was saved (`/live`'s `widths`).
- **venc:** `wbn_venc` holds 30 fps, the CV610's lowest (a sensor mode, as AUTO 60),
  keeps FEC on and sizes the datagram for one a slice, 1042 bytes at 25 % parity,
  about 320 a second. The picture size is the operator's.
- **What it gains and costs.** At one place at about −88 dBm it carried 88 % of the
  video where the range mode carried 17 %; 20 MHz at MCS0 carried 85 %, and with
  less power 10 MHz lasted about one step, roughly 2 dB, longer. Clean it was in
  none. **RC over this link is not dependable at that edge:** 18 of 100 frames a
  second came through, most likely because the camera's repeats leave no air
  (BENCH, the second walk). Near field RC loses about 10 %, its longest gap 58 ms.
  The operator steers over a separate radio.
- A frame takes about 38 ms of air, so about two airings fit D21's 68 ms when a
  whole picture waits; the ground's control waits up to 42 ms behind one (D47).
  The tunnel at its caps (D32) does not fit beside it.
- The ACK timeout stays D22's 64 µs, about 1 km one way at 20 MHz. What it
  reaches at 10 MHz is not known.

Counterparts: blind video at MCS3 has about 3 dB less margin than at MCS2;
a longer frame is more likely to take a bit error at range (BENCH
2026-11-21, D27's counterpart); and B1 saturated one sender, the 8812CU:
at 2200 bytes the 8812BU carries 24.6 Mbit/s at MCS4 and at least 29.4 at
MCS5 toward an MT7612U (BENCH 2026-12-06), 49 % and at most 41 % of the air
at 12 Mbit/s; the 8733BU and 8812EU are measured there at MCS3 only.

A link that cannot hold its video rate breaks up rather than slows down
(D11). If the attenuator (cell 6) shows a useful band where MCS4 fails and
MCS2 still works, a two-state fallback is the most this design would add:
the mode's video rate to its floor when the receipts' cumulative retry share or loss crosses a
threshold, back after N clean seconds with a doubling hold-off. No trial
copies.

## 4. Shape

```
 sender app --datagrams--> [ waybeam-now ] ==DATA, HW ACK + retry, chip lifetime==> [ waybeam-now ] --datagrams--> receiver app
                             | link up/down <------- RECEIPT beacon, 40 Hz -------   |
                             v
                     capacity statement (cap or 0)
```

Both ends run the same program. Nothing flows from an application to the
link except datagrams.

## 5. The link

### 5.1 Frames

- **DATA:** unicast, ACKed by the peer's chip.
- **RECEIPT:** group-addressed, one airing, never ACKed. It is a beacon
  (§5.3).
- **Header:** 12 bytes: version, type, stream bit, trial flag (reserved
  since the redesign), the sender's mode (D39), epoch, and a per-direction frame counter stamped when
  the frame is handed to the radio. Field by field in `docs/WIRE.md`.
- **One datagram is one frame.** At most 3800 bytes (D27); larger is
  rejected and counted. waybeam_venc sends at most 1412 by default
  (`outgoing.maxPayloadSize` 1400); larger is allowed up to the ceiling.
- **The epoch** is random, drawn at process start. A changed epoch resets
  the receiver's state for that peer.
- **The receiver delivers a frame only if its counter is above the highest
  seen.** That also drops the duplicates hardware retry makes when an ACK is
  lost.
- **Addresses** are derived from a configured link id plus a role bit, and
  armed with `SetAckResponder`. They are not the factory MAC.

### 5.2 Delivery, deadlines and priority

- **Delivery is the chip's ACK and retry**, pinned at the frame's own rate
  (`RetryFallback::Off`). Retry limit 7 (D33; 16 under D21): a full chain
  of 8 airings is about 4.4 ms at MCS4 with fast retry (about 7 ms at MCS2),
  inside the lifetime. The figures below are for D21's 17 airings, the
  longest chain the chip allows. It is also the longest one frame holds up the frames behind it.
  Those times are for 1460-byte frames. At the v2 maximum of 3840 (D27) a
  full chain is about 17 ms at MCS4 and 30 ms at MCS2: still inside the
  chip's 68 ms lifetime. On the bench it costs nothing in steady state:
  video waited at most 7 ms in the host queue at up to 3780-byte datagrams,
  and every expiry seen fell in the first second, the startup backlog
  (BENCH 2026-11-21, venc's automatic payload size).
  A limit of 7 was tried and dropped frames at near field, where some need
  9 retries, with no latency gain (`docs/BENCH.md`, the redesign on air).
- **Stale video is bounded inside the chip** (D20). Video goes on the BE
  queue with:
  - the **AC-queue lifetime** at 68 ms: the chip drops a frame that has
    waited longer. It must cover the airtime of the largest frame: a frame
    goes to the chip as a burst, and its last datagram waits for all the
    ones before it. At 20 ms the chip dropped the tail of every IDR-sized
    frame (`docs/BENCH.md`, 2026-11-21); ordinary frames on .232 wait under
    9 ms, so the longer lifetime costs nothing on them;
  - **fast retry**: BE EDCA with TXOP 0 and CWmax = CWmin = 15. Stock BE
    takes 64–96 ms per retry chain.

  These are the devourer knobs `data_on_be`, `be_fast_retry` and
  `ac_lifetime_us`. Measured through `now_bench` with a **30 ms lifetime,
  retry limit 16**, 500/s at MCS4, and a peer that never ACKs, against
  stock (`docs/BENCH.md`):

  | Chip | Stock: delivered age | With the knobs: delivered age p50 / p99 max |
  |---|---|---|
  | 8733BU | 147 ms | 29.4 / 30.8 ms |
  | 8812BU | 279 ms (in-flight bound on) | 29.8 / 31.3 ms |
  | 8812CU | 3.3 s p50 | 29.4 / 30.9 ms |
  | 8812EU | 3.7 s p50 | 29.4 / 30.9 ms |

  On a healthy link the knobs cost about 0.2 ms at p50 on the 8733BU and
  8812BU (0.78 → 0.97 and 1.48 → 1.67 ms) and nothing on the 8812CU and
  8812EU. With them, the send call no longer blocks on a dead peer: 57–63 µs
  against 53–63 ms on the 8812CU and 8812EU.
- **The lifetime needs three bulk-OUT endpoints.** With fewer, devourer
  keeps DATA on an endpoint the lifetime does not reach, silently, so
  `src/radio.cpp` refuses to open such an adapter. All four bench adapters
  have three.
- **Not yet shown at the shipped 68 ms:** the dead-peer table through
  `now_link`, the 8733BU and 8812BU as senders, and an RF blank (checks 3
  and 5).
- **The host does not throttle.** There is no pacer and no in-flight bound
  (D20). A frame goes to the radio as soon as it is next in priority order
  and the link is up. The send call blocking (a full chip FIFO) is the only
  backpressure. It lands in the host queue, which holds video at 4
  datagrams; the sender then stops reading venc's socket (D42), and the
  backlog waits in it until venc stalls or drops (D37).
- **Host deadlines:** video and control 200 ms, a backstop. Older datagrams
  are dropped and counted (`expired`). Order: receipts, control, video.
- **The age budget** for a video datagram is therefore its wait in the video
  socket (48 deep, about 65 ms at 8 Mbit/s; about 70 ms at 12 with its 2200-byte datagrams) and the host queue (4), plus 68
  ms in the chip, plus at most one retry chain.
- **The chip does not count its lifetime drops**, so loss is counted at the
  receiver (`highest − unique`, carried in every receipt) and logged by the
  sender. It is never used to decide anything.
- **No policing.** Control runs at the floor rate, and a control source
  that floods starves video. A sender above the cap is carried while the
  air has room and shows up in `expired` when it does not.
- **Carrier sense stays on**, and the two directions share the air through
  it. Fast retry's CWmax of 15 is less polite than stock BE to other
  stations on the channel (accepted, 2026-11-20). A camera takes the air
  sooner still by default (D47: AIFS 25, no backoff, no wait), which is for
  a channel the link has to itself; `--shared-channel` gives it the chip's
  own access.

### 5.3 The receipt: a beacon

The receiver sends a RECEIPT every 25 ms whether or not it received
anything, at MCS2, about 0.9 % of the air. Its fields (WIRE §5) are
cumulative:
- both epochs;
- the highest counter seen;
- unique frames received;
- how many of those first arrived with the Retry bit set;
- how many intervals ago it last heard the peer.

So any one receipt can be lost; 1–8 % are, near field (`docs/BENCH.md`,
"receipt loss").

It does two things:

- **Liveness**, for link up and down (§5.5).
- **Statistics**, for the log: delivered, lost and retry share per second,
  from the differences between receipts.

It does **not** gate DATA, set the rate, or release anything (D20).

### 5.4 Transmit power (D19)

One level at a time, set at bring-up with `SetTxPowerOffsetQdb` and changeable
live (D43), in quarter-dB units relative to devourer's default for the chip. A
camera in auto (D52) steers it by how the ground hears it
(`src/tx_power.h`).

- **Choosing it.** Each end logs the mean RSSI of what it hears from the
  peer. Set the other end's power so that, at the longest working distance,
  that reading is about 15 dB above the video rate's minimum sensitivity:
  -62, -59, -55 and -51 dBm for MCS2 to MCS5.
- **At arm's length** a receiver can overload, so bench at low power. The
  RTL8812EU is hot even at its −48 qdB floor: about −18 dBm into an 8812BU
  near field.
- What a unit of the setting is worth differs by chip (§8). Set it by the
  logged RSSI, not by the number.

### 5.5 Link up and down

- **Up:** a receipt arrived within the last second, and it says the peer
  heard this end within the last second (`heard_ago` 40 or less). From
  down, it must say `heard_ago` 1 or less, so a receipt that sat in the
  peer's chip through a fade cannot raise the link.
- **Down:** otherwise. The statement says 0 and receipts keep going. DATA
  keeps going too, to the group address (D23): sent once at the mode's video floor (MCS2, or MCS3 in the 12 mode), no ACK,
  counted as `blind`. The peer's receiver rules already accept it (WIRE §7, step 1).
  A unicast frame flagged NOACK in the radiotap would not do: devourer's
  descriptors take the retry count from the config, not from that flag.
- **Down early, a camera (D49):** also once 250 ms have passed with neither
  a receipt nor a frame the chip saw ACKed, if the chip gave up on at least
  4 reported frames since the later of the two (its TX reports, one frame in
  8, read every receipt interval). A receipt or one ACKed report starts both
  the time and the count again. A ground, `--tx-report 0` and a chip without
  reports have the 1 s rule only.
- **A false down** by the 1 s rule needs 40 receipts lost in a row, so
  receipt loss of 1–8 % is harmless. By the early rule it needs 10 lost in a
  row with no frame ACKed in those 250 ms. Under a light jam (2 to 6 % of
  receipts lost) and with the receipts off for 0.8 s while ACKs arrived it
  did not happen (BENCH 2026-12-18), nor on a walk at 25 to 74 % of receipts
  lost. At the far end of a fade it does: five link-downs of 0.1 to 0.5 s
  where the old rule would have held (BENCH 2026-12-19, one pass a build).
- **Declaring down slowly is not free** (BENCH 2026-12-17; first written
  here as "costs little"): frames sent into a dead peer do expire in the
  chip and the send call does not block, but each is aired up to eight
  times first, so in the second before the link went down a silent ground
  got 11 to 16 whole frames of about 52 (4 Mbit/s mode, 12 to 17 more
  broken), and 14 of 51 in auto on the top rung, up to 0.68 s late.
- **The process exits** on any of these, and a supervisor restarts it:
  - a send that has not returned for 2 s. The main loop watches for it, so it
    never just waits for the TX lock: the busy-airtime reading is skipped
    while a send is under way, and a retune keeps watching;
  - sends that return but have all failed for 5 s, 50 or more of them, with no
    pause of a second. A chip
    that takes no more frames refuses a small one after 20 ms instead of
    holding it, and receipts and RC are all a ground sends;
  - a frame counter about to wrap;
  - a USB device that has gone.

### 5.6 Process model

- **Reader thread.** It drains the control socket and the tunnel into
  bounded queues (control 32). A full control queue **drops its oldest
  datagram**, counted, and the new one goes in (D5).
- **Sender thread.** Before each pop it reads venc's video socket into the
  video queue, 4 datagrams, while there is room (D42). While video is full
  it leaves the socket unread, so the backlog waits in the kernel and venc
  stalls or drops whole frames behind it (D37). The time held
  (`in.held_ms`) and the times it emptied the socket (`in.drains`) are
  counted. A second of video
  with no drain is the `host_drops` health reason, as venc's own drops are
  invisible here: while the radio keeps up the socket empties after every
  frame, however busy the air. A shortfall shorter than a second can pass
  unseen. `queue_ms` and `wait_max_ms` do not
  include the wait in the socket. It sends receipts on their 25 ms timer,
  then control, then video, while the link is up. The send call may block;
  reading venc's socket waits behind it (venc's backlog sits in the socket). Idle, it sleeps on venc's socket and a wake
  eventfd (pushes by the reader, receipts, announces, stop).
- **Main thread.** It receives, delivers, sends the statement and prints
  the per-second line. Received datagrams and the statement are written
  without blocking, with a drop counter, never from inside the radio's
  receive callback. Its event lines go to stdout through a thread of their
  own (`src/line_out.h`): a terminal or pipe nobody reads costs those lines,
  not video. Warnings on stderr, and devourer's lines with `-v`, can still block.
- The send call runs with `no_cancel_multipkt`, as p2plink does.

## 6. The capacity statement

One fixed, versioned record, sent as a datagram to configured names every
100 ms (WIRE §9; a camera's always include `@now-stmt`, D40). A reader that is absent or full misses one. It is a
status record: the link acts on nothing (in auto the camera's rule moves the cap it states, D46). The camera's venc adaptor,
`wbn_venc`, reads it (D40, §14).

| Field | Meaning |
|---|---|
| link | up or down |
| capacity_kbps | the mode's cap (8000, 12000, 4000 or 1500, D39, D44), in auto the rung's (4000 to 18000, D46), up or down (D7 before D44: 0 while down) |
| queue_ms | age of the oldest datagram in the video queue |
| expired | cumulative video datagrams dropped at the deadline |
| mode | the camera's mode (version 2, D46): what tells `wbn_venc` auto's rungs from the fixed modes with the same cap |

## 7. Local interface and configuration (D12)

| Socket | Direction | Carries |
|---|---|---|
| video in, control in | application to link | one opaque datagram per frame |
| video out, control out | link to a configured name, or `udp://A.B.C.D:PORT` | one received datagram each; video passes the FEC filter first (D3) |
| statement out | link to configured names | the capacity statement |
| live out | link to a configured name (`--live-out`) | each `/live` snapshot, one JSON object every 50 ms (D25), for a ground app on the same computer |

- **No waybeam-now header on the socket.** There is one socket per stream,
  so an application needs no waybeam-now code.
- **waybeam_venc** feeds the video socket unmodified:
  `outgoing.server=unix://NAME` sends to the abstract name NAME, which
  `now_link --video-in @NAME` binds. Its 1400-byte RTP payload is a
  1412-byte datagram.
- **The ground side** feeds waybeam-hub's RTP input with
  `--video-out udp://127.0.0.1:5600`.
- **The FEC filter** (D3, `include/now/fec.h`) sits before video out and is
  always on. It repairs only a stream that carried venc parity (PT 100) in
  one of its last 8 frames, so a small frame venc sends without parity
  does not disarm the next:
  - In-order packets pass at once.
  - After a gap, later packets wait until the block is rebuilt, or until the
    order shows it cannot be (a later block's parity, the frame's last parity
    datagram, flagged L by venc 0.90.2 and later, or a later frame).
  - Backstops: 50 ms without progress, or 256 datagrams held.
  - Parity is never forwarded.
  - Anything else passes untouched: a stream without parity, and other SSRCs.
  - With an ear (D35) and no parity, video still waits a little after a gap,
    because the other adapter's copy of the missing packet can come after the
    packets behind it. They wait until it is there, or 5 ms, or until 16
    wait; then they go on past the gap. In-order packets pass at once, audio (Opus)
    never waits, and nothing is dropped. A packet lost at both adapters so
    costs up to 5 ms, once, and up to 1 ms more for the loop's wake-up.
  - Counters: `fec.recovered`, `fec.failed_blocks` and `fec.parity` on the
    per-second line and `/health`, `fr`/`ff`/`fp` on `/live`. The health page
    draws them as an FEC chart, an FEC on/off tag and the parity share.
    `fec.reordered` counts packets put back in their place without parity,
    `fec.late_passed` those that came after the wait was over (per-second
    line only). Many of the second say that 5 ms are too short.
- **For a ground app that decodes** there is `now_h265`
  (`include/now/h265_depay.h`): RTP H.265 in, whole access units out, each
  flagged when a loss damaged it (a packet that comes less than 64 behind the
  last one is left out, as if lost), with venc's audio (PT 98) handed over
  apart. It is a library of its own: `now_link` does not link it, and the link
  still knows nothing of the codec (D3).
- **`net.unix.max_dgram_qlen`** bounds a Unix sender's wait. A socket takes
  the value when it is made, so `now_link` sets 48 for its video socket alone
  and puts the system value back (D37); the `up` event's `qlen` is the depth
  the video socket got (the system value without one).
- **Configuration is command-line flags,** plus the state directory:
  - adapter, role, TX power, socket names: flags;
  - link id and channel: the files `link_id` and `channel` in `--state DIR`
    (default `/etc/waybeam-now/state`), each written atomically. The flags
    `--link-id` and `--channel` are only the defaults while a file is
    absent. A camera writes its drawn id (D30); a ground's files come from a
    pick (D31). A ground's `width`, 20 or 10, is there too, with `--width` as its
    default (§3): from a pick and from a change of width that held;
  - a camera's throughput mode (D39, D44, D46): the file `cap` there, its cap in
    kbit/s (`8000`, `12000`, `4000` or `1500`) or `auto` / `auto60`; absent or not a
    mode: `auto` (AUTO 50, D46 2026-12-15). The camera writes it when the
    ground's MODE command changes the mode.
- **What an app may offer** is `now_link --capabilities` (in-process:
  `now_link_capabilities()`): one JSON object, printed without a radio, so a
  ground app keeps no copy that can drift. `features` names what this build
  has, so an app need not guess from a missing key. `channels` and `modes` are
  `/scan`'s `chs` and `caps`; `rungs_kbps` is auto's rungs (D46), lowest
  first; `adapters` lists the USB ids a picker shows, each with its model,
  its longest `--aifs` and range (0: it refuses both, D47), `fast_ack` (D48),
  `widths` (20, and 10 where it has the 10 MHz mode) and `ground_only` and
  `camera_only` (D10). The list is no gate: `now_link` opens any
  `VID:PID` and refuses a flag by what devourer says of the chip, which is
  not always the one the id suggests (an RTL8812EU may carry `0bda:8812`). Keys are
  only added. A `now_link` without the flag exits 64.
- **The ground's range** (D47) is `--range-km N`, 0 to 20: `now_link` sets
  `--aifs` to 43 and 7 more for each km, and stops an MT7612U at 151 and an
  MT7921 / MT7922 at 133 (12 km). It is
  refused where `--aifs` is (an app offers it only where the adapter's
  `range_km_max` is over 0), and `--aifs` wins when both are given. With
  `--mute` it is ignored. For an
  adapter given as `fd:N` the id is not known, and devourer holds the
  MT7612U at 151 itself (the `up` line then shows the value asked for, as it
  does for a `pci:` card).
- **The mode** (D39, D44, D46; the command is WIRE §4) is `POST /mode?kbps=8000|12000|4000|1500|auto|auto60`
  on the ground's health page (the Cameras panel's "Set the camera's video
  cap"). Like a jump it needs the link up with the key on both ends, and is
  refused while a scan or a jump runs. `/scan` lists the caps (`caps`) the
  page offers. To or from 1500 the channel's width changes too (§3): `/live`
  shows `width`, 20 or 10, in use, `widths`, those this end's adapter has, and on
  a ground after the first such change `width_change`: `n` counts the attempts,
  `cap` is the mode asked for, `state` is `asked`, `trial`, `kept`, `reverted`
  (back at the old width) or `refused` (the link was gone). `/live` shows `cap`: a camera's own, and on a ground the one
  its camera's link headers say (no key before the first of them), which is
  the confirmation. In auto (D46) it is the rung's cap, with `auto` true (and
  `auto60` true in AUTO 60) and
  `rung` (1 to 5; on a ground, present while the camera's DATA frames
  come, so also on a view-only ground, and absent 1 s after the last; the
  cap then reads as not known).
- **A ground's rates and view-only reason** (`src/ground_report.h`), so apps
  need not work them out from the running totals. Reports only (D2, D25).
  - `per_s` on `/live` is the last second: `received`, `fec_recovered`,
    `fec_failed` and `lost` a second, `lost_pct` of the frames the camera
    sent, `fec_pct` (recovered, of the source datagrams) and `rssi_dbm`.
    `per_s.now` is the same over the newest interval of at least 40 ms. It
    is absent for the first 0.5 s, and a figure with nothing to go on is
    absent, never 0. `received` counts parity too. Loss shows when the next
    frame is heard: during an outage `lost` is absent, and the outage, a scan
    or a jump is booked at its end. A camera's `/live` has no `per_s`.
  - `view_only_why` on `/live` and on a `/scan` hit says why this ground
    should not transmit to that camera: `other_ground` (the camera heard one
    within 1 s, `heard_ago` 40 or less, and the epoch it holds is not this
    run's), `other_key` (D34) or `none`. **A missing key is not `none`:** on
    `/live` it means no receipt in the last second, elsewhere an older
    `now_link`. `other_ground` on `/live` holds for 5 s, since a camera that
    hears two grounds can seem to hear only one for a while (BENCH
    2026-12-23). A ground that restarts can say it about its own last run
    for up to 6 s.
  - **`none` is what the camera hears now, not leave to transmit.** A linked
    ground in a fade gives it too, so an app never starts transmitting on it
    without the user. Nor does it silence a flying pilot's ground by itself on
    `other_ground` or `other_key`: receipts are untagged, so anyone can forge
    either.
- **A view-only ground** (D50) is `--mute` with `--role 1`. It hands nothing to
  the radio: no ACK, receipt, tunnel, control, jump or mode command, whatever
  is given or posted (a jump or mode gets 409). The video arrives blind (D23),
  or as sent to the linked ground when there is one.
  - `/live` has `mute` true and `up` always false. Without this a camera that
    another ground is linked to would raise this one's link: its receipts say
    it hears "the ground" (`heard_ago`), not which.
  - The verdict is what it hears: `down` for a second with no frame from the
    camera, `degraded` for lost frames over 1 % or a receipt gap, else `good`.
    It says nothing of whether the video decodes. The camera's control for the
    linked ground is counted as heard (`HeardCount`, on every ground): it cannot be verified
    here, and would otherwise read as lost video.
  - "No ACK" is for frames to the link's address. A chip may still answer one
    sent to its own factory address, which nothing on this link uses
    (devourer: the RTL8733BU and MT7612U do, and by its
    code perhaps the RTL8812AU). Silence itself was measured on the RTL8812BU.
  - It is set at start; changing it is a restart, since the ACK responder is
    armed when the radio opens. On a camera `--mute` stays a bench flag.
- **The synced jump** (D32) is `POST /jump?channel=N` on the ground's
  health page (the Cameras panel's "Move the link"). It needs the link up
  with the key on both ends; `/live` shows `jp` (`idle`, `armed`, `trial`),
  `jc` its channel, `cj` whether one may start now, and `km` whose key
  the peer holds (on a ground, the camera's; D34: `ours`, `other`, `none`
  for no key, `unknown` before its first receipt, without our own key, or
  from a build without the check). `km` keeps the last receipt's answer:
  read it with `ra`, the receipt's age. `/scan` lists the
  channels (`chs`) the page offers. A failed jump
  costs at most about 10 s of video. A split (one end committed, the other
  reverted) is found by a scan. A JUMP the camera never received stays
  fresh under the replay rule until the next control frame; replayed, it
  moves the camera alone, which reverts in 10 s: the same cost as jamming.
  Receipts carry no tag (D29), so who forges them too can make it stay there: then a scan finds it.
  A camera ignores a JUMP with more than 500 ms left.
- **An ear while the link runs** (D35) is `POST /ear?adapter=VID:PID@BUS-PORT`
  on the ground, from this computer only and with the header `X-Waybeam: 1`:
  `202`, and it is opened on a thread of its own, so the link and the video go
  on. An ear that is lost is closed the same way. `now_link` looks for none
  itself: who runs it knows what is plugged in and at which USB speed. `/live`'s
  `ea` says whether one runs, `now_link`'s lines `{"ev":"ear","what":...}` what
  became of it (`lost`, `on`). `409` while there is one, one is being opened or
  closed, for the link's own adapter, with adapters given as `fd:N`, and at
  10 MHz for one that the adapter table (`--capabilities`) has without that width. One
  the table does not know gets `202`, is not brought up, and the log says why. An ear
  without it that runs when the link changes to 10 MHz is lost, and does not come back by itself.
- **The ground's scan and pick** (D31) are `POST /scan` and
  `POST /pick?channel=N&link_id=HHHH&width=10` (without `width`: 20) on the health page, ground only; the
  list is `GET /scan`. While the scan runs the ground transmits nothing:
  its sender idles and the radio refuses a send already waiting (a frame
  already in the chip's FIFO may still air on the first scanned channel).
  The ACK responder stays armed; it answers only this ground's own node
  address, so only a camera with the same link id on a scanned channel would
  get an ACK. A channel the chip refuses is listed and skipped.
- **Occupancy.** Each dwell is also measured, so the user can pick a quiet
  channel. After the first scan, `/scan` carries `seq` (the scan's number since start), `dwell_ms`
  (the window `frames` counts over, after the settle), `occ_rx`, `busy_src`
  and `occ`: one entry per dwelt channel, as
  `{"ch","frames","rssi_max","busy_pct","busy_ms"}`.
  - `frames` counts the dwell's frames from no link: not control frames, and
    only with a good FCS where the chip passes it. `rssi_max` is the
    strongest of them, `null` when there were none. What a chip hands up
    differs: a Realtek end with `own_addr_only` (D24) drops other stations'
    unicast, so it counts only beacons and group frames (`occ_rx` `group`).
    The filters of the MT7612U, MT7921 and MT7922 are inert (`all`). The counts compare between
    scans of one ground, not between chips.
  - `busy_pct` is devourer's busy window (`ArmChannelBusy`), armed when the
    tune returns; `busy_ms` is its length. On Realtek it is the hardware's
    140 ms from there (the settle included); on the MT7612U, arm to read,
    about 150 ms. Realtek uses CLM, which counts receive-side deferral,
    non-Wi-Fi energy included (`busy_src` `clm`); the MT7612U uses its MAC
    channel timers, which count its own TX as busy too (`chtime`); `busy_src` is `null` on a chip without one. The ground
    sends nothing while it scans, and a scan starts once the home channel's
    window has finished (a Jaguar1/2 trigger mid-window does not restart it;
    the ground stays silent up to about 0.2 s longer).
    `null` means no reading (the arm failed or the window was spoiled), never
    a quiet channel. One window is a sample (devourer measured a per-window
    spread of about 36 points on an ambient channel), so rank channels on
    several scans.
  - **On the home channel** the ground arms 200 ms windows back to back while
    no scan or jump owns the radio. `/live` shows the last second's mean as
    `bp` (`-1`: no reading), and `bt` is 1 when the ground sent during those
    windows (its receipts and control: the MT7612U then counts them too).
    The figure includes the link's own video. The per-second line carries
    the same as `busy.pct` and `busy.own_tx`. A camera reports `-1`: arming
    and reading take the TX mutex, which lengthened its longest video send
    from 2.7 to 10 ms on .232, and its CLM reads low while it sends (4–7 %
    beside the ground's 33 %, BENCH 2026-11-22).

## 8. The adapters, as measured

One unit each, near field. Sources: `docs/BENCH.md`; devourer at the
vendored commit (`third_party/README.md`).

| Adapter | devourer chip | TX path, stock | Notes |
|---|---|---|---|
| 8733BU | 8733B | data on the management queue; send blocks ~9 ms | `tx.report` (one per frame, measured 2026-11-21) |
| 8812BU | 8822B | admits a frame in ~28 µs; queues 120+ in the chip | `tx.report` |
| 8812CU | 8822C | not yet run in this repo | |
| 8812EU | 8822E | data on BE; 64.8 ms retry chains; send blocks 30–85 ms on a dead peer | `tx.report`; up 4.75 s after open |
| 8812AU | 8812A (Jaguar1) | data on BE (LOW endpoint), 68 ms lifetime, no BE fast retry (devourer skips it); deaf peer: delivered age max 69 ms | `tx.report`; host FCS checked |
| MT7612U | MT7612U | ground only (D10): no chip lifetime; control 300/300, 0 retried | no `tx.report`; FCS stripped; cell 2 MCS2 13.2 Mbit/s as receiver |
| MT7921, MT7922 (PCIe; `NOW_PCIE`, on in a PC's build) | MT7921, MT7922 | ground only (D10): no chip lifetime | `tx.report`; FCS stripped; the MT7922 opens each acknowledged frame with RTS |

- **The devourer knobs** (§5.2) make all three measured chips behave alike:
  a 9.2 ms chain on a dead peer, delivered age at the lifetime, and no cost
  on a healthy link.
  - They are in upstream OpenIPC/devourer (#595, #598–#601), which
    waybeam-now vendors unmodified since 2026-11-24; the snokvist fork that
    carried them is retired (`third_party/README.md`).
- **The 8812CU** is the remaining chip to run (cells 1, 2 and the knob
  trial).
- **Power steps differ about fourfold:**
  - 8733BU: about 1.8 dB per 8 units;
  - 8812BU: about 2 dB;
  - 8812CU: about 2.6 dB;
  - 8812EU: 2.4–7 dB.

  Set power by RSSI (§5.4).
- **TX reports are the chip sensor** (D25), sampled one frame in 8. Every
  frame cost the camera 76 ms/s of CPU at 775 frames/s (113 → 189 ms/s); one
  in 8 costs 19 (113 → 132). All four chips report.
- **Considered and left out:**
  - A-MPDU, 40 MHz and busy-airtime sensing (USB batching: D41);
  - carrier sense off (not possible on the 8733BU);
  - per-packet or automatic power.

## 9. Best guesses and what overturns them

| Guess | Value | Overturned by |
|---|---|---|
| Video rate (D45: the 8 and 12 modes) | MCS4 | Cell 6 |
| Retry limit | 16 | Cell 6: a sweep of 3, 7 and 16 near the MCS4 edge, comparing receiver loss with latency p99 |
| Chip lifetime (video) | 68 ms | A frame larger than 68 ms of airtime at the video rate (its tail is dropped), or latency p99 too high for the operator |
| Host video deadline | 200 ms, a backstop (D37) | — |
| Control deadline | 200 ms | Cell 5 |
| No pacer | — | Check 4: control p99 over 10 ms with video at the cap (passed at MCS4 only, p99 8.3 ms; a video rate of MCS2 or 3 lengthens a burst to about 9.5 ms and likely fails it) |
| Receipt interval | 25 ms | Cell 4: receive cost on the SSC338Q too high |
| Link down | 1 s without a receipt saying the peer hears us | Cell 5 |
| Early link-down, a camera (D49) | 250 ms with neither a receipt nor an ACKed TX report, and 4 reported frames the chip gave up on | A false down on a return path that is lossy but alive (none under a light jam, BENCH 2026-12-18, nor at 25 to 74 % of receipts lost on a walk, BENCH 2026-12-19; at the far end of a fade it goes down for 0.1 to 0.5 s where the old rule holds), or a hole the operator still finds too long |
| Every send failing: exit | 5 s and 50 sends (`SendFails`) | A restart while the chip would have recovered, such as a ground beside a strong interferer: it costs the video a few seconds each time. Not seen on the bench |
| Resync after a forged frame (WIRE §7.8) | 32 DATA frames, 64 or more behind; 8 receipts, 32 or more behind; with an ear, unless the other adapter follows near the top; 64 late datagrams in the FEC filter (`kFecLateRun`) | A resync on a link nobody forges on (`highest` going down within one epoch). In a simulation (2026-12-30) it took an ear, an outage and one adapter 32 or more frames behind at that moment, and cost a few datagrams delivered twice; the largest lag measured is about 12 ms. On air, with and without an ear: about 31 datagrams lost for each forged video frame, no false resync seen (BENCH 2026-12-30). No defence against a steady attacker: one forged frame for every 31 real ones still stops the video |
| Queues | video 4, control 32; video socket 48 deep | The stall run on .142 (D37) |
| Full input queue | video holds (D37); control drops the oldest | — |
| FEC filter backstops | 50 ms stall, 256 datagrams held | A device run where a hold ends on a backstop rather than on order, or a keyframe block larger than the bound |
| An ear's late packets, no parity | video waits up to 5 ms or 16 packets behind a gap (`kEarHoldUs`, `kEarHoldPackets`). Measured 2026-12-26 (BENCH), two RTL8812BU on a PC, near field, ground muted: had the first adapter missed a packet, the other's copy would have come after the packet behind it by at most 0.4 ms with both at USB 3 (1 to 2 % of packets), at most 0.8 ms with the ear at USB 2 (47 %), and with every core busy by up to 7.5 ms (99 % within 2.6). Not measured: other chips, a phone, a weak signal | A ground with an ear and parity off where `fec.late_passed` is more than a small part of `ear.late`, or where the wait after real losses is seen |
| TX power | devourer's default for the chip | A receiver overloaded at the working distance, or RSSI short of the target at the longest |
| Tunnel: what never goes on the air | multicast (224.0.0.0/4) and broadcast (255.255.255.255, 10.5.0.3) are dropped and counted (`tun.drop_multicast`); a bench host's discovery daemons (SSDP, WS-Discovery, mDNS, IGMP) sent them into wbn0 unasked | An application that needs broadcast or multicast over the tunnel |
| Tunnel caps: queue, then drop | 16 packets held per cap (operator, 2026-11-22); at 500 kbit/s that is up to about 360 ms before a bulk packet reaches the control queue, whose 200 ms deadline starts only then. Bulk TCP reached about 470 kbit/s one way (pure drop: about 170). Latency-sensitive traffic belongs on port 14550 or RC, not bulk | Interactive use (SSH, a web UI) that stalls behind a transfer |
| One row per camera, its strongest channel | A camera is on one channel, and D30 ids are unique. Bench 2026-11-22: the RTL8812EU camera near the ground was also heard 25-30 dB weaker at +60 MHz (channel 112 for 100) by both the MT7612U and the RTL8812CU ground, so the scan lists the camera once, on its strongest channel, and names the others (`also`) | Two cameras sharing an id, or a weak far camera whose real channel reads weaker than a leak elsewhere |
| Scan dwell: 150 ms, the first 10 ms dropped | A camera sends a receipt every 25 ms, so a dwell hears about 5 of a camera on that channel even at 10 % loss; the whole scan is 25 dwells plus 25 retunes: 3.9 s without video on an RTL8812CU ground (retune at most 24 ms), but 24.7 s on the MT7612U, whose backend has no fast retune (each one a full channel set, up to 0.85 s), and 9.6 s on an MT7922 | A chip whose retune takes so long the dwell misses receipts, or a camera that misses no ground and sends fewer receipts |
| Upgrade: a camera's first start draws a new id | A camera that ran with the shared default 5742 gets a random id at its first start on this build; its grounds find it by a scan and a pick. `--link-id 5742` in the camera's config, once, keeps the old id instead | Many deployed pairs to move at once |
| The 12 mode's air (D39) | §3: 65 % at MCS3 with its 2200-byte datagrams on a quiet channel (8733BU, 8812BU, 8812EU); 69–73 % at MCS3 and 51 % at MCS4 from the 8812CU, and 67–69 % and 53 % from a camera's 8733BU, on a channel with about 150 foreign frames a second (BENCH B1, 2026-11-27; the estimate was 61 % and 44 %); 69 % and 51 % at 1400 bytes, from cell 2's saturated rates | BENCH cell B1: 12 Mbit/s needs over 70 % of the air at MCS3. On the line on 2026-11-27 from the 8812CU (73 % toward the 8812AU, 69–70 % toward the MT7612U), under it from the 8733BU (67–69 %); MCS3 stays (operator) |
| The 12 mode's swap is clean | from one frame to the next, nothing lost or reordered (`tests/link_test.cpp`: no radio) | BENCH cell B2: a swap damages a frame other than through the IDR it causes, or control p99 passes 10 ms at the mode's MCS4 |
| venc's FEC following the link (D40) | `auto` by default (operator, 2026-11-27, after B3); the images ship with venc's FEC on, and D33 was ruled with it on. B3 (near field): `auto` toggled on every mute, caused no keyframe, cut parity by two thirds, and damaged 1 frame in four runs against `keep`'s 0 | BENCH cell B3: `auto` shows more broken frames than always-on beyond run-to-run spread |
| FEC hold-off | 10 s up without a break (`--fec-hold-s`); the SSC338Q bundle ships `FEC="keep"` instead (2026-11-28), since a toggle is an IDR there | A link that flaps slower than the hold-off on CV610, or a SigmaStar camera whose always-on parity costs more picture than its keyframes did |
| `wbn_venc` reads venc back | every 10 s, and before each write; every 1 s while venc is away | A restarted venc at the wrong bitrate for too long, or the reads costing the camera too much |
| `wbn_venc`'s venc watchdog (D40, 2026-12-05) | starts venc after 5 s with no venc process, within 60 s of a restart it asked for when there is no pidfile, at most once per 30 s and three times until venc answers | A venc restart (its fork+exec gap) that takes longer than 5 s without any venc process; a pin whose venc dies later than 60 s after it; a start that itself takes the camera down (the hardware run) |
| The standard datagrams | 1400 bytes in the 8 mode, 2200 in the 12 mode, held by `wbn_venc` (D40); 1400 before the link has stated a cap. B1 (2200 bytes 13 % faster at MCS3) and B2's size arms (the 12 mode at 2200 bytes costs the camera no more than the 8 mode; at 1400 bytes 40 % more `now_link` CPU) both kept 2200, 2026-11-27 | BENCH cell B1's 2200-byte arm not saturating faster than its 1400-byte arm at MCS3; cell B2's size arms showing no saving in the camera's CPU, interrupts or airtime; or a range run where the longer frames cost more than they save (BENCH 2026-11-21, D27's counterpart) |
| A camera that boots blind | venc's saved bitrate stands until the link is up and states its cap; a saved 12000 on a camera in the 8 mode is then blind video at MCS2 on about 86 % of the air | A boot where that costs frames the operator cares about |
| RC slot: what qualifies | UDP to port 14550, at most 128 bytes, first frame CRSF RC channels (address 0xC8, 0xEE or 0xEA; type 0x16); everything else to 14550 is telemetry | An RC source that batches several frames per datagram past 128 bytes, or another RC framing |
| USB TX packing (D41) | on for an RTL8733B camera (B4: 1.5 frames a transfer, `now_link` −11 % in the 8 mode, −15 % in the 12; control RTT +0.2 ms p50 in the 12 mode) | Damaged frames or duplicates beyond the unpacked arms' spread, a camera where packing saves under 10 % of `now_link`, or a jammed channel: a packed transfer stays longer in devourer's cancellable 100 ms bulk window (the 8733B sends through `tx_sync`), where a cut transfer can stall TX |
| Auto TX power (D52) | Heard between -60 and -55 dBm at the ground (operator, 2026-12-23, after a walk; -45 and -40 before). In a model a 25 dB block within 0.1 s then costs about 60 frames, 0.11 s of picture, where -45 and a fixed full power lose none; a 15 dB one costs that too where full power is heard at -45. One weak reading alone does nothing; down 4 qdB a second, up at once by 4 qdB for each dB missing, where for 300 ms after a step up what is missing counts from the power before it (so one dip is not made up for twice; in a model the camera then trails a 40 dB/s fade by up to 3.8 dB, and one 30 dB deep, looked at every 200 ms, lost 409 frames instead of 351); the limit after 0.5 s without word or over 1 % lost (three at least) of the frames so far in a second, or 6 % retried over the whole of it, and 10 s there before a step down; no lower than -52 qdB, under which an RTL8733BU got no reliably weaker (2026-12-23, one sweep) | Against a fixed power at the limit on the same path: more link-downs, more rung drops or more damaged frames than between two fixed runs; a power that keeps moving on a still link; near field, under 3 dB saved |
| Auto (D46, 2026-12-13): the fast return | After a drop of two rungs or more, back to the rung that had held with one clean window (250 ms) before each probe, no probation on the return's up-steps, no doubling for a failed return probe; it lapses 10 s after the latest blip, and a blip within 10 s of the last remembers at most one rung below that one's. The settle stays a whole window. Each step's reason and window are in the camera's `rung` line. Left out: an early settle by frame counter, and a two-rung tier | BENCH A3 with a 5→1 arm and a link-down arm: a fast return that fails its probe more often than a normal climb, a return to a rung that collapses again within seconds, or rung changes per minute in a walk or flight well above the old rule's |

**Not shown by any of this:**
- Every number here is near field.
- None is real video.
- Control is authenticated (D29) but not encrypted: anyone on the channel
  can read it, and anyone can watch the video (D28).

## 10. Guardrails

- Let the chip deliver and expire. The host orders, prioritises, watches
  liveness and counts; it does not model the air or throttle on feedback.
- One fixed rate per stream, in each mode (D39: the user changes the mode; nothing in the link does). No negotiation and no per-chip path in the
  core. One exception is auto (D46): its rule, outside the core, moves
  video's rate and cap by rung; every other stream stays at MCS1. D52
  adds a second: a camera's TX power in auto, also outside the core.
- One beacon, which never gates DATA while the link is up.
- Two streams in strict priority and no scheduler beyond that.
- One kind of local interface.
- A core of at most about 1,500 lines beside the radio glue (operator,
  2026-11-22; about 1k before the PSK, tunnel and jump work). If it grows,
  ask what crept in.

## 11. Checks, in order

The first design's cells 1–3 have passed on the 8733BU, 8812BU and 8812EU
(`docs/BENCH.md`). For the redesign:

1. **The 8812CU:** cells 1 and 2 and the knob trial.
2. **The tail without the bound:** `now_link` at 700 × 1412 B/s for 25 s,
   both directions, knobs on. Pass: p99 under 5 ms, max under 15 ms, 0 lost.
3. **Freshness after an outage:** stop the receiver for 2 s, and blank it
   for 100–300 ms. Pass: the worst delivered age is under the host deadline
   plus the lifetime.
4. **Control without a pacer:** video at the cap in 12-packet bursts, with
   50/s of control. Pass: control p99 under 10 ms.
5. **A dead, deaf and intermittent peer** at video rates, with control the
   other way (cell 5).
6. **The envelope (attenuator):** fixed MCS2 against fixed MCS4, and the
   retry limit sweep. That decides the fallback (§3) and D21's limit.
7. **On the SSC338Q** beside real waybeam_venc (cell 4).

## 12. Where the build goes

1. Done (first design): radio glue, the pure core, `now_bench`,
   `now_link` over sockets, and the statement.
2. Done (2026-11-20): the snokvist devourer fork vendored, BE, lifetime
   and fast retry configured in `src/radio.cpp` with the endpoint guard.
   Upstream comes later, as one complete change.
3. Done: the rate loop, trial copies, pacer, in-flight bound, write-off and
   tail arithmetic removed; link up/down and the statistics kept.
4. Done: video deadline 20 ms in `include/now/queue.h`; retry limit 16 and
   lifetime in `include/now/radio.h` (20 ms, then 68 ms from 2026-11-21).
5. Checks 2–4 run (8812CU ↔ 8812BU). **Next, before flight:** the dead-peer
   and RF-blank runs through `now_link` at the shipped settings with each
   chip sending, the 8812BU on a USB 2 port, the attenuator (check 6), and
   the SSC338Q (check 7).

`now_bench` keeps `--no-ack`, and gains `--retry N` and `--lifetime-us N`
(0 = the stock chip) for the D21 sweep and stock comparisons.

## 13. Prior art

Hardware ACK as the only delivery mechanism, with no association: ESP-NOW.
Bounding queue age instead of queue length: CoDel's sojourn time, and
802.11's own MSDU lifetime.

## 14. The camera's RC relay, OSD and venc adaptor (wbn_rc, wbn_osd, wbn_venc)

Three small C programs beside now_link. The first two were moved out of
waybeam-hub (69f98d6, relicensed GPL by its author), each without LVGL or
SDK headers; they ride the tunnel like any other IP traffic. None touches
the radio.

- **`wbn_rc`** (`src/rc/`) forwards CRSF RC frames from UDP 14550 to the
  flight controller's UART at 420000 baud, verbatim: only address `0xC8`,
  type `0x16`, length 24 passes. A frame that has started on the UART is
  always finished; a newer RC frame replaces only one not yet begun. One
  sender owns the lock until it is silent for 1 s. The FC's CRSF telemetry
  goes back to that sender's 14550, and stops when it goes silent.
- **`wbn_osd`** (`src/osd/`) reads MSP DisplayPort (MSPv1, cmd 182) from the
  FC's UART at 115200 and draws the character grid onto the encoder's overlay:
  - Star6E: one MI_RGN region, ARGB4444, handle 8 on VPE 0/0;
  - CV610: one ss_mpi region, handle 8 / layer 1 on VENC 0/0, double-buffered,
    rebuilt after a venc restart (which deletes it).
  - The cell is 2k×3k pixels, `k` the largest that fits the encoded size
    (from venc's `/api/v1/modes`); 720p gives 24×36 cells, 1080p 36×54.
    Only changed cells are copied, 5 times a second by default (`--hz`).
  - A full-screen change (the FC's menu, its stats screen) costs the encoder
    one large frame, a burst on the link. It is not capped (operator choice).
- **`wbn_set`** (`src/set/`, D51) applies what a ground asks for with
  `POST /set?name=value` (the header `X-Waybeam: 1`, and an IPv4 address, `localhost` or `*.local` as
  Host, are needed, so a web page cannot send it; the ground's `/mode` conditions hold). The 202's body is the
  request's number, `n` in the answer.

  | SET | values | |
  |---|---|---|
  | `txpwr_qdb` | -127 to 0 | on trial for 20 s; the answer is `st=trying` |
  | `txpwr_qdb` | `auto` | automatic (D52), saved at once, not on trial, and taken during one (it ends it) |
  | `txpwr_keep` | the power on trial | saves it; `no_trial` when it has gone back |
  | `fec` | `auto`, `on`, `off` | `on` and `off` are live: venc's next restart has its own again |
  | `rec` | `0`, `1` | needs a card: `no_card` |
  | `rec_boot` | `0`, `1` | record from power-on |

  The camera's values are `set` in the ground's `/live`, all strings, for 6 s
  after the last SETTINGS: `txpwr_qdb` (as the radio has it), `txpwr_saved`
  (not in auto), `txpwr_auto` (1: auto is on; no such key: the camera is older than it),
  `txpwr_max` (the camera's limit, D52, only with one),
  `trial` (only during one), `fec`, `rec`, `card`, `rec_boot`, and `n`, `st`
  (`applying`, `trying`, `ok`, `back`, `refused`) and `why` (`bad`, `busy`,
  `trial`, `moving`, `no_trial`, `no_card`, `limit` (over the camera's), `failed`, `timeout`) of the last
  request. A value not known is left out. **One at a time:** an app sends its
  next request once the last has its answer (`trying` for a new power, else
  `ok` or `refused`; a trial ends later in `ok` or `back`). `ok` comes with the
  values it made. A number that has not shown up 3 s after its 202 was not
  taken: ask again. An answer already there before the POST is an older one.
  `set` in `--capabilities` says this ground can ask; `set` in `/live`, that
  the camera answers. No `set` there at all: an older camera or
  one without `wbn_set`, no key, or a view-only ground, which cannot check the
  tag. During a trial only the power may be set, during a jump nothing.
  A trial lives in `now_link` (`src/tx_power.h`), so it ends whatever happens
  to `wbn_set`; a chip that refuses the way back is asked again until it takes it;
  and a restarted `now_link` comes up on the saved power.
- **`wbn_venc`** (`src/venc/`, D40) reads the capacity statement on the
  abstract socket `@now-stmt` and sets venc through its API: over venc's
  control socket when it is at `/var/run/waybeam.ctl` (venc 0.97.0's
  `system.ctlSocket`, off by default), else HTTP on 127.0.0.1:80. What it
  sets is D40; the rule itself is `src/venc/venc_rule.h`, and how it writes
  is the head of `src/venc/wbn_venc.c`. It also starts a venc that died (D40,
  2026-12-05; `venc_watch` in the rule).
- **One UART, one program.** A camera with one FC UART runs one of them; the
  init scripts refuse a shared UART (DISTRIBUTION.md §4).
