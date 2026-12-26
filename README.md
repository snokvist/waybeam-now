<h1 align="center">waybeam-now</h1>
<p align="center">Digital FPV video from a camera to the ground, over cheap USB Wi-Fi adapters. No Wi-Fi network, no pairing, low delay.</p>
<p align="center">
    <a href="LICENSE"><img alt="License: GPL-2.0-only" src="https://img.shields.io/badge/license-GPL--2.0--only-ff5a1f"></a>
</p>

waybeam-now is the radio link between one camera and one viewer. It drives the Wi-Fi adapter on each end directly, through
[devourer](https://github.com/OpenIPC/devourer), and lets the adapter's chip do the fast work: confirm each packet, send a lost one again, and throw
away what is too old to be worth showing. The idea comes from ESP-NOW.

```mermaid
flowchart LR
  subgraph Camera
    V[Encoder<br>H.265, sound] --> L1[now_link]
  end
  subgraph Ground
    L2[now_link] --> A[Viewer<br>such as fpvNOW]
  end
  L1 == "video, 5 GHz" ==> L2
  L2 -. "what arrived, 40 times a second<br>radio control, settings" .-> L1
```

**Just want to watch?** Use [**fpvNOW**](https://github.com/snokvist/fpvNOW), for the PC and the Steam Deck. It has the ground end built in: nothing here
needs to be installed on that side.

> [!WARNING]
> This is early software, built with a lot of help from AI and tried mostly on a bench. Its range has not been measured. Do not fly by it alone: keep your drone in
> sight, and have a spotter.

## What it does

- **Repairs lost video:** a lost packet is sent again within milliseconds, for as long as it is still useful.
- **Keeps going one way:** when the way back fails, the camera still sends, and the viewer shows what arrives.
- **Adapts:** in the Auto modes the camera changes speed and picture quality with the link.
- **Carries more than video:** sound, your radio's sticks to the flight controller, and the camera's settings page, over a link with a key.
- **Finds cameras:** the ground scans all 5 GHz channels, and moves camera and viewer to another channel together.

| Mode | Video | |
|---|---|---|
| **Auto 50**, **Auto 60** | 4 to 18 Mbit/s | follows the link, at 50 or 60 frames a second |
| **12**, **8** | 12 or 8 Mbit/s | fixed |
| **4** | 4 Mbit/s, 50 frames a second | the slowest and most robust rate |

## What you need

**An adapter on each end:**

| Adapter | Camera | Ground |
|---|---|---|
| RTL8733BU, RTL8812EU, RTL8812AU | yes, the installer finds it | yes |
| RTL8812CU | yes | yes |
| RTL8812BU | yes, but not with the ready camera build | yes |
| MT7612U | no | yes |
| RTL8822CE, the Steam Deck LCD's own card | no | yes, with a [small steady loss](https://github.com/snokvist/waybeam-now/issues/120) |

**A camera** that runs [OpenIPC](https://openipc.org) with the [waybeam encoder](https://github.com/OpenIPC/waybeam). Tried on the bench: **SSC338Q** (IMX415) and
**Hi3516CV610** (IMX662). SSC378QE builds exist, hardly tried.

Setting up a camera means building and flashing its system: [step by step](docs/DISTRIBUTION.md). It is not yet for beginners.

## Before you fly

- **Change the key.** Every camera package starts with the same key, which is in this repository. Anyone who has it can control your camera. On the camera's settings
  page, under **Link key**, set your own passphrase, and enter the same one in the viewer. Make it long. Do it over the network cable: over the radio others could read it.
- **Change the camera's root password.** The camera images come with a known one.
- **Nothing is encrypted.** The key only keeps others from controlling the camera. Anyone near can watch the video, and read the rest.
- **Transmit power and channel are up to you.** The driver knows no legal limits. The camera's settings page can set a limit for its power.

## Build

CMake 3.20, a C++20 compiler, Ninja and libusb-1.0:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build -L now
```

For a camera it is a cross build: [docs/DISTRIBUTION.md](docs/DISTRIBUTION.md#2-building).

## Run it by hand

On the ground, with the video as RTP to a viewer on UDP port 5600:

```bash
sudo build/now_link --adapter 0bda:b812 --role 1 --video-out udp://127.0.0.1:5600
```

Then open `http://localhost:8093/`: it shows how the link is doing, and its scan finds your camera. On the camera the installed service does the same with `--role 0`.
`now_link --help` lists every option.

To use control as well, both ends need the same key, as a file with 32 hex digits. This makes one from a passphrase, the same way as the viewer and the camera do:

```bash
printf 'waybeam-now:%s' "your long passphrase" | sha256sum | cut -c1-32 > psk && chmod 600 psk
```

With `--psk psk --tun` the camera is then at `10.5.0.1` for its settings page and SSH.

## Documentation

| | |
|---|---|
| [DISTRIBUTION](docs/DISTRIBUTION.md) | Build, flash and set up a camera; its services and settings page |
| [ARCHITECTURE](docs/ARCHITECTURE.md) | How the link works, and every decision behind it |
| [WIRE](docs/WIRE.md) | The format on the air, byte by byte |
| [BENCH](docs/BENCH.md) | What was measured, and how |
| [CLAUDE.md](CLAUDE.md) | Rules for contributors and AI agents |

These are working papers, written along the way: exact, but not easy reading.

## License

[GPL-2.0-only](LICENSE), because the devourer driver holds Realtek code under version 2 alone. Parts by others keep their own licence, beside them:
[third_party](third_party/README.md), [the OSD font](packaging/osd/NOTICE).
