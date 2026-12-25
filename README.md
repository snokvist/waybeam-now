# waybeam-now

A strictly 1:1 802.11 link layer on the
[devourer](https://github.com/OpenIPC/devourer) userspace driver, modelled on
ESP-NOW. It is built for low-to-medium-range links that are robust and
low-latency, and it doesn't care which application is sending.

- **Delivery** is the chip's hardware ACK and retry (limit 7, D33), pinned at the
  frame's own rate. **The chip expires stale frames** (a 68 ms AC-queue
  lifetime and fast retry). The host never throttles on feedback.
- **The video rate is the mode's** (D45): MCS4 in the 8 and 12 Mbit/s modes,
  MCS1 in the 4 Mbit/s range mode; one stream, 20 MHz, 5 GHz. The mode is
  switched live from either end. Blind video goes at the mode's slowest rate
  that carries its cap: MCS2, MCS3 (65 % of a quiet channel's air at 12 Mbit/s,
  BENCH B1) and MCS1.
- **A receipt every 25 ms** is the peer's beacon. It carries link up/down and
  statistics, and never gates data.
- **A capacity statement** gives the cap while the link is up and 0 while it
  is down. The link never calls into an application; on the camera a small
  adaptor, `wbn_venc`, reads the statement and sets the encoder's bitrate.
- **Received frames are checked on the host:** the FCS is recomputed, and USB
  zero-copy RX stays off. On ARM cameras, the chip's CRC bit alone was not
  enough (`docs/BENCH.md`, 2026-11-20 and 2026-11-21).

Target adapters: RTL8733BU, RTL8812BU, RTL8812CU, RTL8812EU, RTL8812AU, and the
MT7612U as the ground only. The camera is
an SSC338Q.

## Status

- **The link:**
  - `now_link` carries datagrams between Unix sockets (UDP is also an
    output option) and runs on the SSC338Q next to waybeam_venc.
  - `now_bench` is the bench tool.
  - The design is `docs/ARCHITECTURE.md` (redesigned on 2026-11-20).
- **Proven on the bench** (`docs/BENCH.md`):
  - venc's real video carried from the camera to the ground (cell 4);
  - the kernel fix for zero-copy RX on the SSC338Q;
  - the devourer fix for frames that never left the chip;
  - the 68 ms chip lifetime.
- **devourer** is vendored unmodified from upstream OpenIPC/devourer, which
  carries the AC-queue knobs and fixes (`third_party/README.md`).
- **Not built yet:** releases. How the lean camera image, venc and waybeam-now
  are built, flashed and installed is in `docs/DISTRIBUTION.md`.

## Build

Requires CMake ≥ 3.20, a C++20 compiler, and libusb-1.0 (found with
pkg-config).

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build -L now
```

The cross build for the SSC338Q is in `docs/DISTRIBUTION.md` §2.

## Run

On the camera, venc sends to `unix://now-video`:

```bash
now_link --adapter 0bda:a81a --role 0 --video-in @now-video
```

On the ground, the link hands the video on as RTP on UDP:

```bash
sudo timeout -k 2 600 build/now_link --adapter 0bda:f72b --role 1 --video-out udp://127.0.0.1:5600
```

`now_link --help` lists the rest: `--channel`, `--link-id`, `--state`, `--txpwr-qdb`,
`--control-in`/`--control-out`, `--psk`, `--tun`, `--statement-out`. A viewer recipe is in
`docs/DISTRIBUTION.md` §4.

The camera draws its own link id at first start and keeps it, with the
channel, in `/etc/waybeam-now/state` (`--state DIR`). The ground finds it
with the scan button on its health page (`http://<ground>:8093/`): pick a
camera, and the ground restarts on it. `--link-id` and `--channel` only apply
while that directory holds no value.

Control needs the same pre-shared key on both ends (`--psk FILE`, 32 hex
digits, mode 600); video works without one:

```bash
head -c 16 /dev/urandom | hexdump -e '16/1 "%02x"' > /etc/waybeam-now/psk && chmod 600 /etc/waybeam-now/psk
```

With the key on both ends, `--tun` makes control an IP tunnel instead of the
control sockets: interface `wbn0`, camera 10.5.0.1, ground 10.5.0.2, capped at
500 kbit/s. The ground reaches the camera's hub, SSH and web UI at 10.5.0.1;
CRSF RC to 10.5.0.1:14550 takes the RC slot (docs/ARCHITECTURE.md D32).

## Bench

```bash
sudo build/now_bench --adapter 0bda:f72b --role 0 --probe
sudo timeout -k 2 30 build/now_bench --adapter <A> --role 0 --pps sat --mcs 4 --duration 20
sudo timeout -k 2 30 build/now_bench --adapter <B> --role 1 --pps sat --mcs 4 --duration 20
```

`now_bench` also takes `--retry`, `--lifetime-us`, `--no-ack` and
`--tx-report` for the sweeps in `docs/BENCH.md`.

## Docs

- `docs/ARCHITECTURE.md`: the design and the operator's rulings.
- `docs/WIRE.md`: the wire format, version 3.
- `docs/BENCH.md`: the bench cells and results.
- `docs/DISTRIBUTION.md`: the lean camera image, installing the userspace,
  the planned releases, and upstream follow-ups.
- `third_party/README.md`: where the vendored devourer comes from and why.
- `CLAUDE.md`: agent and contributor rules.

GPL-2.0-only ([LICENSE](LICENSE)): the vendored devourer has Realtek code under version 2 alone. Parts by others keep their
own licence, beside them: `third_party/`, `packaging/osd/NOTICE`.
