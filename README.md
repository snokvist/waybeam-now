<h1 align="center">waybeam-now</h1>
<p align="center">Digital FPV video from a camera to the ground, over cheap USB Wi-Fi adapters. No Wi-Fi network, no pairing, low delay.</p>
<p align="center">
    <a href="LICENSE"><img alt="License: GPL-2.0-only" src="https://img.shields.io/badge/license-GPL--2.0--only-ff5a1f"></a>
</p>

waybeam-now is the radio link between one camera and one viewer. It drives the Wi-Fi adapter on each end directly, through
[devourer](https://github.com/OpenIPC/devourer), and lets the adapter's chip do the fast work: confirm each packet, send a lost one again, and throw
away what is too old to be worth showing.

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
- **Carries more than video:** sound, and with a key the camera's settings page and an RC link to the flight controller. fpvNOW does not send your sticks, and flying by
  this RC link is untried.
- **Finds cameras:** the ground scans the 5 GHz channels, and with the key moves camera and viewer to another one together.

| Mode | Video | |
|---|---|---|
| **Auto 50**, **Auto 60** | 4 to 18 Mbit/s | follows the link, at 50 or 60 frames a second |
| **12**, **8** | 12 or 8 Mbit/s | fixed |
| **4** | 4 Mbit/s, 50 frames a second | the slowest and most robust rate |

## What you need

**An adapter on each end:**

| Adapter | Camera | Ground |
|---|---|---|
| RTL8812BU, such as TP-Link Archer T3U or T3U Plus | only in a build without `NOW_CAMERA` | yes, the best choice for fpvNOW |
| RTL8812EU, RTL8812AU | yes, the installer finds it | yes |
| RTL8733BU | yes, the installer finds it | no: it cannot receive LDPC, which the camera's video may use |
| RTL8812CU | yes, set `ADAPTER` by hand | yes |
| MT7612U | no | yes |
| MT7921, MT7922, PCIe cards on Linux | no | yes, with [some setup](#a-pcie-card-as-the-ground) |
| RTL8822CE, the Steam Deck LCD's own card | no | with fpvNOW. About one start in 20 is bad: many receipts are lost and the video stays at a low rate until `now_link` is started again |

**A camera** that runs [OpenIPC](https://openipc.org) with the [waybeam encoder](https://github.com/OpenIPC/waybeam). Tried on the bench: **SSC338Q** (IMX415, IMX335) and
**Hi3516CV610** (IMX662). SSC378QE builds exist, hardly tried.

Setting up a camera means building and flashing its system. [The notes](docs/DISTRIBUTION.md) are the author's own: they name folders and tools you do not have, and
there is no ready image to download yet. Flashing can go wrong: make a backup first, and have a serial adapter at hand.

## Before you fly

- **You are responsible for what you transmit.** The driver knows no legal limits and does not look for radar (channels 52 to 144). Check which channels and how much
  power your country allows. The camera's settings page can limit its power.
- **The camera transmits as soon as it has power,** and does not make room for others: use a channel nobody else is on, never two cameras on one, and switch
  off the cameras you do not fly. One close by disturbs yours on another channel too.
- **A new camera sends at about 6 % of its adapter's power,** a level for the bench, so its range is short. Raise it on the camera's settings page, under **TX power**, before
  you fly. It cannot be raised from the ground once the link is lost.
- **Do not change the mode in flight.** On an SSC338Q, going from Auto 60 back to Auto 50 once froze the picture until the camera was restarted.
- **Change the key.** Every camera package starts with the same key, and it is published here. Anyone who has it can change your camera's settings, and send sticks to your
  flight controller if you use that. Connect the camera by network cable, open `http://` and its IP address, and set a long passphrase of your own under **Link key**. Not
  over the radio: others could read it. Enter the same one in the viewer (fpvNOW: **Camera key**).
- **Change the camera's root password.** It is `12345` at first: `ssh root@` and the camera's address, then `passwd`.
- **Nothing is encrypted.** The key only keeps others from controlling the camera. Anyone near can watch the video, and read the rest.
- **Sticks over this link:** keep your normal radio link. If you try it anyway, set and test the flight controller's failsafe with the props off: nothing else stops the
  drone when the link is lost.

## Build

On Ubuntu:

```bash
sudo apt install build-essential cmake ninja-build pkg-config libusb-1.0-0-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build -L now
```

For a camera it is a cross build: [docs/DISTRIBUTION.md](docs/DISTRIBUTION.md#2-building).

## Run it by hand

On the ground, with the video as RTP to a viewer on UDP port 5600:

```bash
sudo build/now_link --adapter 0bda:b812 --role ground --http-local --video-out udp://127.0.0.1:5600
```

Put your adapter's id from `lsusb` in place of `0bda:b812`. **It transmits as soon as it starts.** Open `http://localhost:8093/`, scan, and pick your camera: now_link saves it
and ends. Start it again, and the video comes. A command to watch it is in [DISTRIBUTION](docs/DISTRIBUTION.md#4-installing-the-bundle), all options in `build/now_link --help`.

### A PCIe card as the ground

An MT7921 or MT7922, a common Wi-Fi card in laptops and small PCs, works as the ground on a Linux PC with its IOMMU on. **While now_link runs, the PC has no Wi-Fi from
that card.** Unpack the card's firmware (Ubuntu's is compressed), and find its address:

```bash
sudo apt install zstd
mkdir -p ~/mt79-fw && for f in /lib/firmware/mediatek/WIFI_*79[26][12]*.zst; do zstd -dfq "$f" -o ~/mt79-fw/"$(basename "$f" .zst)"; done
lspci -D | grep -E 'MT792[12]'
```

This takes the card from its kernel driver, runs now_link, and gives the card back when it ends. Put your card's address in place of `0000:02:00.0`, both times:

```bash
sudo bash third_party/devourer/tests/mt7921_run.sh 0000:02:00.0 build/now_link --adapter pci:0000:02:00.0 --fw-dir ~/mt79-fw --role ground --http-local --video-out udp://127.0.0.1:5600
```

If now_link says "this build has no PCIe support", the build folder is an older one: run the first `cmake` line above again with `-DNOW_PCIE=ON`, and build.

A USB adapter can listen beside it: add `--ear` and its id from `lsusb`. The first change to a channel costs about 0.1 to 0.5 s of video, and `--txpwr-qdb` does not lower all
that an MT7922 sends.

### Control

To use control as well, both ends need the same key, as a file with 32 hex digits. This makes one from a passphrase (8 to 63 plain characters), as fpvNOW and the camera do:

```bash
(umask 077; printf 'waybeam-now:%s' 'your long passphrase' | sha256sum | cut -c1-32 > psk)
```

With `--psk psk --tun` the camera is then at `10.5.0.1`, for its settings page and SSH.

## Documentation

| | |
|---|---|
| [DISTRIBUTION](docs/DISTRIBUTION.md) | Build, flash and set up a camera; its services and settings page |
| [ARCHITECTURE](docs/ARCHITECTURE.md) | How the link works, and every decision behind it |
| [WIRE](docs/WIRE.md) | The format on the air, byte by byte |
| [BENCH](docs/BENCH.md) | What was measured, and how |

These are working papers, written along the way: exact, but not easy reading.

## License

[GPL-2.0-only](LICENSE), because the devourer driver holds Realtek code under version 2 alone. Parts by others keep their own licence, beside them:
[third_party](third_party/README.md), [the OSD font](packaging/osd/NOTICE). Rules for contributors: [CLAUDE.md](CLAUDE.md).
