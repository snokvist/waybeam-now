# Distribution: the lean camera, its userspace, and releases

This repo will hold the camera distribution for waybeam-now: the lean base
image, waybeam_venc, and waybeam-now, released together as tested sets. **No
release is built yet**: we are still experimenting. This file keeps the recipes
and the knowledge, so nothing has to be rediscovered when we do build one.

Status on 2026-11-21: one camera, .232 (SSC338Q, imx415, RTL8812EU), runs the
lean image with the userspace installed by hand as in §4.

## 1. The pieces

| Piece | Comes from | Lands on the camera as |
|---|---|---|
| Lean base image | snokvist/builder, profile `ssc338q_waybeam_lean` (`devices/waybeam-lean/`, PR #26, merged `08784de`) | kernel (mtd2) + squashfs rootfs (mtd3), flashed |
| Kernel usbfs fix | OpenIPC/linux#280, carried by builder package `infinity6e-usbfs` until it merges (§6) | inside the kernel |
| waybeam_venc | `waybeam_venc` (binary named `waybeam`) | `/usr/bin/waybeam`, `/etc/waybeam.json` |
| Sensor drivers | `waybeam_venc/sensors/star6e/sensor_imx{335,415}_star6e.ko` | `/lib/modules/4.9.84/sigmastar/sensor_imx{335,415}_mipi.ko` |
| Tuned ISP bins | `builder/package/waybeam-distribution-star6e/files/` (e.g. `imx415_greg_fpvXVIII-gpt200.bin`) | `/etc/sensors/` |
| waybeam-now | this repo, `now_link` | `/usr/bin/now_link` |

**The base carries no sensor driver.** OpenIPC's stock imx415 driver lists
different modes from venc's own: the same `sensor.mode = 3` is 1472x816@120 on
the stock driver and 1728x972@100 on venc's. With the stock driver and a config
written for venc's, the ISP stalled (`ISP P0 FIFO FULL` in dmesg, venc printing
`waiting for encoder data`). The sensor driver therefore always travels with
the venc config that names its modes.

**The base keeps:** mhal and all 13 `mi_*` modules, `sensor_config.ko` (the
boot loader's sensor detection uses it), the stock ISP bins as a fallback,
`load_sigmastar`, ipctool, dropbear, the u-boot env tools, libopus (venc audio;
without it venc falls back to PCM), the PWM kernel patch the hub needs, and USB
host plus usbfs (all devourer needs). No WiFi stack, no curl.

## 2. Building

### Lean base image (builder)
```
cd builder && ./builder.sh ssc338q_waybeam_lean
```
`builder.sh` deletes and re-clones `openipc/` (OpenIPC/firmware, depth 1) every
run, copies `package/*` and the one device dir in, and runs `make BOARD=`.
By hand, on an existing clone, after editing the profile:
```
cp devices/waybeam-lean/br-ext-chip-sigmastar/configs/ssc338q_waybeam_lean_defconfig openipc/br-ext-chip-sigmastar/configs/
cp devices/waybeam-lean/general/scripts/excludes/ssc338q_lean.list openipc/general/scripts/excludes/
cd openipc && make BOARD=ssc338q_waybeam_lean TARGET=$PWD/output
```
Output: `openipc/output/images/uImage.ssc338q` and `rootfs.squashfs.ssc338q`.
Check `tar tf rootfs.ssc338q.tar` for what you expect (and do not expect):
Buildroot's rootfs is not what a recipe wrote until you look.

- The variant is `lean`, so the exclude list is `ssc338q_lean.list` and
  `/etc/os-release` says `BUILD_PLATFORM=ssc338q_lean`. The existing
  `devices/waybeam` profiles' exclude lists never run (the build looks for
  `ssc338q_waybeam.list`, not `_eu`/`_au`); the lean profile does not have that
  bug.
- Sizes on 2026-11-21: kernel 1987 KiB of a 2048 KiB partition, rootfs about
  3980 KiB of 8192 KiB.
- The `ERROR: we shouldn't have a /etc/ld.so.conf` lines in the build log are
  Buildroot's own guard text, not failures.

### waybeam_venc
```
cd waybeam_venc && make build SOC_BUILD=star6e
```
The toolchain is `waybeam_venc/toolchain/toolchain.sigmastar-infinity6e`. The
binary loads the SigmaStar MI libraries with `dlopen`, so it needs only libc
and libm from the base. Sensor drivers are built with venc's `drivers`
targets and vendored under `sensors/star6e/`; .232 runs
`sensors/star6e/sensor_imx415_star6e.ko` (md5 prefix `f5942bc2`).

### now_link
```
PKG_CONFIG_LIBDIR=/home/snokvist/dev/waybeam-p2p/pc \
cmake -S . -B build-ssc338q -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=/home/snokvist/dev/waybeam-p2p/cmake/toolchain-ssc338q.cmake \
  -DP2P_SSC338Q_TOOLCHAIN=/home/snokvist/dev/waybeam-coordination/waybeam_venc/toolchain/toolchain.sigmastar-infinity6e \
  "-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc"
cmake --build build-ssc338q --target now_link
arm-openipc-linux-gnueabihf-strip -o now_link.stripped build-ssc338q/now_link
```
- libusb is linked statically, from waybeam-link's armv7 build
  (`waybeam-link/build/ssc338q/libusb/libusb-1.0.a`), found through pkg-config
  (`waybeam-p2p/pc/libusb-1.0.pc`). Without `PKG_CONFIG_LIBDIR` the host's
  libusb headers are picked up and the cross compiler refuses them.
- Do not point the toolchain at `builder/openipc/output/host`: `builder.sh`
  deletes it on its next run.
- libstdc++ and libgcc are linked in too, so the binary needs only libc,
  libm and the loader: the lean SSC338Q image does not ship libstdc++ (the
  split-NOR base from 2026-11-21 dropped it, and a dynamic now_link then
  fails to start).
- The stripped binary is about 3.6 MB (`e91369e`).

## 3. Flashing a lean camera

Over Ethernet. Serial is not required; connect the console (ttyS0, 115200)
only if the camera does not come back.

1. **Back up first.** Raw partitions if there is no backup yet
   (`cat /dev/mtdN`), and always the overlay: `ssh root@cam 'tar cf - -C / overlay' > overlay.tar`.
   The flash wipes the overlay, and with it configs, calibration, hand-installed
   drivers and the SSH key. .232's are in
   `builder/backups/232-pre-lean-20261121/` and `232-pre-usbfs-20261121/`.
2. Check `cat /proc/cmdline` contains `8192k(rootfs)`.
3. Copy both images to `/tmp` with `scp -O` and compare `md5sum` with the build.
4. Flash:
   ```
   sysupgrade --kernel=/tmp/uImage.ssc338q --rootfs=/tmp/rootfs.squashfs.ssc338q -z -n -f -x
   ```
   `-z` no self-update, `-n` wipe the overlay, `-f` force, `-x` no reboot.
   sysupgrade writes the kernel, then the rootfs, then erases the overlay, and
   ignores a dropped SSH session. A failed write exits before the erase, so
   an erased overlay means both images were written.
5. **The SSH session drops and the key stops working** once the overlay is
   erased; the old image keeps running from RAM with a password you may not
   know. Power-cycle the camera. (`-x` has also rebooted .232 by itself once.)
6. After the reboot: log in as root with password `12345` (the stock OpenIPC
   hash). The host key changed, so remove the old one first:
   `ssh-keygen -R <ip>`. Put your key back in `/root/.ssh/authorized_keys`.
7. Check: `uname -v` (the new build), `grep BUILD_PLATFORM /etc/os-release`
   = `ssc338q_lean`, `lsmod` shows mhal and the 13 `mi_*`, no `cfg80211` or
   `8812eu`, and `df /overlay` is nearly empty.

**Restore over serial** (at the u-boot prompt, Ctrl-C at power-on;
`bootdelay=0`):
```
setenv ipaddr <cam-ip>; setenv serverip <tftp-ip>
tftpboot ${baseaddr} mtd2.bin; sf probe 0; sf erase 0x50000 0x200000; sf write ${baseaddr} 0x50000 ${filesize}
tftpboot ${baseaddr} mtd3.bin; sf probe 0; sf erase 0x250000 0x800000; sf write ${baseaddr} 0x250000 ${filesize}
sf probe 0; sf erase 0xA50000 0x5B0000
reset
```
**Do not use `run urnor`** on these cameras: u-boot's `rootsize` is 0x500000
(5 MiB) while the partition is 8 MiB, so a rootfs over 5 MiB (the old 7.1 MiB
image, any raw `mtd3.bin`) is written onto flash that was never erased.
Erase 0x800000 explicitly as above, or `fw_setenv rootsize 0x800000` first.

## 4. Installing the userspace by hand (how .232 runs today)

1. **Sensor driver**, then reboot (a `.ko` swap needs one; `load_sigmastar`
   loads it at boot by the u-boot env `sensor`):
   ```
   cat sensors/star6e/sensor_imx415_star6e.ko | ssh root@cam 'cat > /lib/modules/4.9.84/sigmastar/sensor_imx415_mipi.ko'
   ```
2. **venc config.** venc reads `/etc/waybeam.json` from a fixed path. For
   waybeam-now, `outgoing.server` is `unix://now-video`. The sensor mode index
   in it is only meaningful with venc's driver (§1).
3. **Socket queue.** `echo 256 > /proc/sys/net/unix/max_dgram_qlen` before
   venc and now_link start (venc warns that the default 10 is too shallow;
   the kernel copies the value into each socket at creation). The queue that
   fills is now_link's receiving socket, so the bundle's `S96waybeam-now`
   raises it before now_link creates that socket; venc's CV610 init does not
   raise it.
4. **venc**: `/usr/bin/waybeam`, started at boot by venc's own
   `init.d/S95waybeam` (it also raises the socket queue of step 3).
5. **now_link** on the camera: `/usr/bin/now_link`, started at boot by
   `packaging/S96waybeam-now` from `/etc/waybeam-now/now_link.conf`
   (`packaging/now_link.conf`, with `ADAPTER` filled in). By hand:
   ```
   now_link --adapter 0bda:a81a --role 0 --txpwr-qdb -48 --video-in @now-video
   ```
   The init script refuses while the config names no adapter or
   `waybeam_hub` runs, restarts `now_link` 2 s after it exits, logs only
   warnings (`/tmp/now_link.log`, capped) and leaves the per-second report
   to the health page. Stop it (`/etc/init.d/S96waybeam-now stop`) before a
   bench run by hand. The link id and channel live in
   `/etc/waybeam-now/state` (D30): a camera on this build draws its id at
   its first start, so a ground still on the old shared `5742` must scan and
   pick it, unless `--link-id 5742` is added to `ARGS` before that first
   start. A bench run by hand should pass its own `--state` (a directory in
   `/tmp`), so it neither reads nor writes the service's values.
   and on the ground (8733BU on the dev host):
   ```
   sudo timeout -k 2 <s> now_link --adapter 0bda:f72b@1-1.2 --role 1 --txpwr-qdb -96 --video-out udp://127.0.0.1:5600
   ```
6. **Viewer on the dev host** (RTP H.265 on UDP 5600):
   ```
   gst-launch-1.0 -q udpsrc port=5600 buffer-size=4194304 \
     caps="application/x-rtp,media=video,clock-rate=90000,encoding-name=H265" \
     ! rtph265depay ! h265parse ! vulkanh265dec ! vulkandownload ! videoconvert ! autovideosink sync=false
   ```
   - Hardware decode is Vulkan Video on the Radeon 760M. This Ubuntu's Mesa
     ships no Radeon VA-API driver (`mesa-va-drivers` has no candidate); VA-API
     would need a third-party package.
   - `avdec_h265 max-threads=4` in place of the Vulkan pair decodes in software.
   - No `rtpjitterbuffer`: loopback is in order, and `drop-on-latency` drops
     packets itself.
   - Kill the viewer with `pkill -x gst-launch-1.0`, never `pkill -f` with a
     string your own shell's command line contains.

## 5. The release (planned, not built)

**A release is a tested set**, named for the set and not for one component,
e.g. `camera-set-2026.11.21`. Its notes pin the builder, waybeam_venc and
waybeam-now commits it was built from and the bench run that tested it.
Assets:

| Asset | Contents |
|---|---|
| `lean-ssc338q-<set>.tar` | `uImage.ssc338q`, `rootfs.squashfs.ssc338q`, md5s |
| `waybeam-venc-<ver>-ssc338q.tar` | `/usr/bin/waybeam`, `json_cli`, `/etc/waybeam.json` (installed only when absent), the tuned ISP bins, the sensor drivers under their `_mipi.ko` names, `S95waybeam` |
| `waybeam-now-<ver>-<platform>.tar` | `/usr/bin/now_link` (stripped), `S96waybeam-now`, `/etc/waybeam-now/now_link.conf` (installed only when absent). Built by `packaging/mkbundle.sh <now_link> <out dir> <BUILD_PLATFORM>...`; installed by its `install.sh` |
| `install.sh` | the same script in every bundle |

Copies of the files go on the page, not links: builder's and venc's own release
pages hold one rolling build each, so a link does not stay pinned. waybeam-now
is a **private** repo, so downloads need a GitHub login; fine while a host
pushes to the camera, not if cameras ever pull.

**Bundle rules** (one shape for every repo):
- Plain `tar` (busybox tar on the camera has no `-z`), files at their rootfs
  paths, plus `MANIFEST` (version, allowed `BUILD_PLATFORM`, sha256 and size
  per file).
- `install.sh`, run from `/tmp`, re-runnable:
  1. refuse unless `uname -m` is `armv7l` and `BUILD_PLATFORM` is allowed;
  2. check every sha256;
  3. check free space on `/overlay` with margin (a full overlay once left
     truncated binaries on .232);
  4. stop the service; per file: truncate the old one (`: > f` frees blocks
     when `rm` cannot), copy to `f.new`, check, `mv` over;
  5. never overwrite an operator config;
  6. a sensor driver change says that a reboot is needed.
  `install.sh --remove` deletes what MANIFEST lists and leaves the configs
  and the state directory (`/etc/waybeam-now/state`).
- **One radio owner.** waybeam-now, a standalone waybeam-link and the hub with
  its in-process link all claim the same USB adapter. Each init script refuses
  to start while another owner runs (`pidof`, never `ps | grep`), and the
  waybeam-now one also refuses while its config names no adapter, so an
  install or reboot never radiates unconfigured.
- Logs go to `/tmp`, never the overlay.
- Space: hub 2.3 MB, now_link 3.2 MB, venc 0.3 MB against a 5.7 MiB jffs2
  overlay. All three together are not yet shown to fit; check `df /overlay`
  after every install.

## 6. The kernel patch and when it retires

- `builder/package/infinity6e-usbfs/` holds the two commits of
  OpenIPC/linux#280 and adds them to `LINUX_PATCHES` only when
  `BR2_PACKAGE_INFINITY6E_USBFS=y`.
- The kernel comes from the moving
  `openipc/linux/archive/sigmastar-infinity6e.tar.gz`. Once #280 merges, the
  patch step fails ("reversed or previously applied"). That failure is the
  signal: delete the package and its defconfig line in one commit.
- Trap: Buildroot keeps a tarball already in `dl/`. A local tree goes on
  building the old kernel with the patches long after the merge. Delete
  `dl/linux/sigmastar-infinity6e.tar.gz` to pick up the new one.

## 7. Settled findings that shape the distribution

| Finding | Consequence | Record |
|---|---|---|
| Zero-copy USB RX on an unpatched 4.9.84 kernel hands up stale cache lines | waybeam-now keeps `rx_zerocopy = false` and checks the FCS on the host | BENCH 2026-11-20, 2026-11-21 |
| On a patched kernel, zero-copy saves no CPU: off 118.7 and 117.7 ms/s, on 121.0 (kernel `#12`, 90 s each) | **Zero-copy stays off by default**, patched or not. The kernel fix still matters for anything that turns zero-copy on (waybeam-link does by default) | this file; logs `bench/logs/2026-11-21-rxfilter-A/z0,z1,z0b,zL2` |
| A frame whose USB transfer is an exact bulk-size multiple never airs | fixed in the devourer fork `2d54fec`, vendored by PR #20 | BENCH 2026-11-21 |
| A 20 ms chip lifetime drops the tail of every keyframe-sized frame | lifetime 68 ms (D21), PR #19 | BENCH 2026-11-21 |
| Stock and venc sensor drivers disagree on mode indices | no sensor driver in the base; venc's travels with venc | §1 |

## 8. Upstream follow-ups

Each item is closed only with our own verification on hardware.

| Item | State | What closes it |
|---|---|---|
| **OpenIPC/linux#280** (usbfs mmap of coherent memory + submiturb double free, branch `sigmastar-infinity6e`, from snokvist/linux `fix/usbfs-mmap-coherent-and-double-free`) | open since 2026-11-21 | Answer review comments. After merge: a lean build fails at the patch step; retire `infinity6e-usbfs` (§6), rebuild from a fresh `dl/`, flash, and rerun the zero-copy arm (expect 0 `rx.fcs_host`, 0 `rx.parse_abort`, 8 `/dev/bus/usb` mappings). |
| Same fix for `infinity6` and `infinity6b0` | deferred: no hardware. Their `devio.c` is byte-identical to infinity6e's | A PR per branch if we get a board to test on. |
| **snokvist/devourer#5** (single frame on an exact bulk multiple) | **closed** 2026-11-21, superseded by upstream #592 | — |
| **OpenIPC/devourer#592**, the bulk-multiple fix | **merged** `636c2f3` (2026-11-21). The maintainer reproduced it on an 8812BU and an 8812CU. Their follow-ups (8733B and Jaguar1 onto the helpers, Jaguar3 `send_built_block` re-padded, Kestrel ZLP) landed as **#594**; our #596 was closed as superseded | The Jaguar3 reserved-page download still has no pad: fix only if a boundary-length download reproduces a fault on hardware. |
| **OpenIPC/devourer, RX filter switches** (`drop_ctrl`, `own_addr_only`; BENCH 2026-11-21 busy channel) | **merged** as #595 (`c15672a`); vendored; on in `now_link` (D24). The review's notes 1–3 are in **OpenIPC/devourer#598** (open) | #598 merged; then re-vendor. |
| **OpenIPC/devourer, the AC-queue knobs** (`23cf1c5`, `4e3b65b`) | fork only. They go upstream when verified on all four chips and the operator says so | Verify on the 8812EU, 8812BU, 8812CU and 8733BU; one PR; then return `third_party/README.md` to plain upstream once merged. |
| The Jaguar1 single-frame path | **not affected** (8812AU, USB3): 662 frames on an exact 1024-byte transfer, 0 lost, confirmed by usbmon (BENCH 2026-11-21). No pad, no devourer change. | USB2 not run. |
| builder's existing waybeam profiles never apply their exclude lists | found, not fixed | A snokvist/builder PR if those profiles stay in use. |
