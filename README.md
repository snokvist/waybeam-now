# waybeam-now

A strictly 1:1, ESP-NOW-style 802.11 link layer on the
[devourer](https://github.com/OpenIPC/devourer) userspace driver. It is for
low-to-medium range, robust, low-latency links, and does not care which
application is sending.

- **Delivery** is the chip's hardware ACK and retry, pinned at the frame's
  own rate. **The chip expires stale frames** (a 68 ms AC-queue lifetime and
  fast retry); the host never throttles on feedback.
- **One fixed video rate**, MCS2–5 set by the operator (default MCS4); one
  stream, 20 MHz, 5 GHz. Every rate carries the 8 Mbit/s cap.
- **A receipt every 25 ms** is the peer's beacon: link up/down and
  statistics, never a gate on data.
- **A capacity statement** says the cap while up, 0 while down. The link
  never calls into an application.

Target adapters: RTL8733BU, RTL8812BU, RTL8812CU, RTL8812EU.

**Status:** redesigned 2026-11-20 (`docs/ARCHITECTURE.md`). The wire codec,
the receiver rules, link up/down and the stream queues are built and
unit-tested. `now_link` is the link over Unix datagram sockets (and UDP
out); `now_bench` is the bench tool. devourer is vendored from the snokvist
fork for its AC-queue knobs (`third_party/README.md`).

## Build

Requires CMake ≥ 3.20, a C++20 compiler, and libusb-1.0 (pkg-config).

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build -L now
```

## Bench

```bash
sudo build/now_bench --adapter 0bda:f72b --role 0 --probe
sudo timeout -k 2 30 build/now_bench --adapter <A> --role 0 --pps sat --mcs 4 --duration 20
sudo timeout -k 2 30 build/now_bench --adapter <B> --role 1 --pps sat --mcs 4 --duration 20
```

See `docs/BENCH.md`.

## Docs

- `docs/ARCHITECTURE.md`: the design and the operator's rulings.
- `docs/WIRE.md`: the wire format, version 1.
- `docs/BENCH.md`: the bench cells and results.
- `CLAUDE.md`: agent and contributor rules.

GPL-2.0-or-later, like the vendored devourer.
