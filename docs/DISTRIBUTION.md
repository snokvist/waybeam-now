# Distribution: the lean camera, its userspace, and releases

waybeam-now ships to cameras as **tested sets**: a lean firmware image that
carries the encoder (waybeam_venc), plus a now_link bundle installed onto the
overlay. Each set is a release on this repo, with every file attached (§5).

**Status on 2026-11-28:** both bench cameras run the images of
`camera-set-2026.11.28` with the bundles of `camera-set-2026.11.28d`. The first
set was `camera-set-2026.11.22`. Only the newest set is kept.
- **.232** (SSC338Q, IMX415, RTL8812EU) is now at **192.168.2.119**. The image
  replaced its placeholder MAC (§3).
- **.181** (Hi3516CV610, IMX662, RTL8733BU) is now at 192.168.2.142.

## 1. The pieces

| Piece | Comes from | Lands on the camera as |
|---|---|---|
| SSC338Q lean image | snokvist/builder `ssc338q_waybeam_lean` (`devices/waybeam-lean/`, #26, #27) | one `firmware.bin` (uImage, then the squashfs) on the split NOR layout, flashed |
| CV610 lean image | snokvist/builder `hi3516cv6xx_waybeam_lean` (`devices/waybeam-lean-cv610/`, #28) | FIT kernel and squashfs rootfs, flashed |
| Maruko lean image | snokvist/builder `ssc378qe_waybeam_lean` (`devices/waybeam-lean-maruko/`) | one `firmware.bin` on the split NOR layout, flashed (§3) |
| waybeam_venc | builder's `package/waybeam`, pinned to OpenIPC/waybeam `2ca7b6b` (0.90.0) | **in the image**: `/usr/bin/waybeam`, `/etc/waybeam.json`, `/etc/init.d/S95waybeam` |
| SSC338Q sensor drivers | venc's `drivers/`, built against the image's kernel (`BR2_PACKAGE_WAYBEAM_STAR6E_OWN`) | in the image: `/lib/modules/4.9.84/sigmastar/sensor_imx{335,415}_mipi.ko` |
| CV610 encoder runtime | venc: `load-cv610-online`, `S95waybeam.cv610`, `open_sys_config_imx662.ko`, `open_pm_stub.ko`, `libsns_imx662.so` | in the image: `/usr/bin`, `/usr/lib/cv610/` |
| Kernel usbfs fix (SSC338Q) | OpenIPC/linux#280, carried by builder's `infinity6e-usbfs` until it merges (§6) | inside the kernel |
| waybeam-now | this repo: `now_link`, `wbn_rc`, `wbn_osd`, `wbn_venc`, `packaging/` | the bundle, on the overlay: `/usr/bin/{now_link,wbn_rc,wbn_osd,wbn_venc}`, `/etc/init.d/S96waybeam-now`, `S97wbn-rc`, `S97wbn-venc`, `S98wbn-osd`, `/etc/waybeam-now/` |
| SD card for recording | FAT32, the operator's | mounted by the image's mdev under `/mnt` (§4, Recording) |
| OSD font sheets | msposd's Betaflight sheets (GPL-3.0, `packaging/osd/NOTICE`) | the 720p sheet in the bundle, at `/usr/share/osd/` (installed when missing, never replaced); the 1080p sheet copied by hand |

**The sensor driver travels with venc's config.** OpenIPC's stock imx415
driver lists different modes from venc's. The same `sensor.mode = 3` is
1472x816@120 on the stock driver and 1728x972@100 on venc's. With the stock
driver and a config written for venc's, the ISP stalled: `ISP P0 FIFO FULL`
in dmesg, and venc printing `waiting for encoder data`. The SSC338Q image
therefore builds venc's drivers and installs them over the stock names.

**Both images' `/etc/waybeam.json` is the same setup:**
- Output: `unix://now-video`, venc FEC on, Opus on the video socket
  (`audioPort: 0`).
- Video: 1280x720@100 with the sensor mode auto-picked (`mode: -1`),
  `resilience: racing` (fast intra refresh, 2 s GOP), 6 slices, CBR
  8000 kb/s.

Checked at the ground on both boards: 100.0 fps, 6 slices per frame, no IDRs
(the intra refresh replaces them), and video and audio with 0 RTP gaps.

**The images also share these choices:**
- **Root has the standard bench password** (`/etc/shadow` in the image).
  Upstream's first-boot claim gate (`/usr/sbin/openipc-claim`, root's login
  shell) counts any non-empty root password as claimed and passes
  `ssh … '<command>'` straight through, so a freshly flashed camera can be
  set up over SSH. Change it on any camera that leaves the bench.
- **No kernel Wi-Fi stack**: no `cfg80211` and no `8812eu` or `8733bu` driver.
  now_link claims the USB adapter from userspace.
- **CV610 only:** the image has no `load_hisilicon`. venc's
  `load-cv610-online` loads the MPP modules and refuses to start once
  `open_pm` is loaded, so the stock `S70vendor` must find nothing to run.
  The image keeps one stock sensor plugin, `libsns_imx335.so`. The vendor PQ
  library (`libbin.so`) is not shipped, so `isp.sensorBin` does nothing;
  venc only warns.

## 2. Building

### The images (builder)
```
cd builder && ./builder.sh ssc338q_waybeam_lean
cd builder && ./builder.sh hi3516cv6xx_waybeam_lean
```
`builder.sh` re-clones `openipc/` (OpenIPC/firmware, depth 1), copies
`package/*` and the one device directory in, and runs `make BOARD=`. **The
upstream clone moves**, so two builds of the same builder commit can differ.
In the 2026-11-22 set the SSC338Q image
sits on OpenIPC/firmware `fd2528a` and the CV610 image on `803fea5`; the
release notes pin both.

| Profile | Output in `openipc/output/images/` | Size |
|---|---|---|
| `ssc338q_waybeam_lean` | `openipc.ssc338q-nor-lean-split.tgz` (`firmware.bin.ssc338q` inside) | `firmware.bin` 5824K of 15808K (2026-11-28); the kernel is read up to 2048K |
| `hi3516cv6xx_waybeam_lean` | `fitImage`, `rootfs.squashfs`, `firmware.bin` | FIT 2.05 MB of 2752K; rootfs 3.88 MB of 8 MB (2026-11-22) |
| `ssc378qe_waybeam_lean` | `openipc.ssc378qe-nor-lean-split.tgz` (`firmware.bin.ssc378qe` inside) | `firmware.bin` 5568K (2026-12-13) |

- **CV610 `firmware.bin`** is the FIT followed by the rootfs at the next
  64 KB block. The fork's sysupgrade and `mkfullimage.sh` read that layout.
  **Never write it raw at 0x50000**: flash `fitImage` and `rootfs.squashfs`
  with sysupgrade (§3).
- Check `unsquashfs -l` for what you expect, and for what you do not:
  Buildroot's rootfs is not what a recipe wrote until you look.
- The `ERROR: we shouldn't have a /etc/ld.so.conf` lines in the build log are
  Buildroot's own guard text, not failures.

### waybeam_venc
It is built inside the image, from the pin in builder's
`package/waybeam/waybeam.mk`; a new venc is a pin bump and a rebuild. For a
bench binary by hand: `cd waybeam_venc && make build SOC_BUILD=star6e`. It
loads the SigmaStar MI libraries with `dlopen`, so it needs only libc and
libm from the base.

### now_link, SSC338Q (glibc)
```
PKG_CONFIG_LIBDIR=/home/snokvist/dev/waybeam-p2p/pc \
cmake -S . -B build-ssc338q -DCMAKE_BUILD_TYPE=Release -DNOW_CAMERA=ON \
  -DCMAKE_TOOLCHAIN_FILE=/home/snokvist/dev/waybeam-p2p/cmake/toolchain-ssc338q.cmake \
  -DP2P_SSC338Q_TOOLCHAIN=/home/snokvist/dev/waybeam-coordination/waybeam_venc/toolchain/toolchain.sigmastar-infinity6e \
  "-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc"
cmake --build build-ssc338q --target now_link
arm-openipc-linux-gnueabihf-strip -o now_link.stripped build-ssc338q/now_link
```
- **libusb** is linked statically, from waybeam-link's armv7 build
  (`waybeam-link/build/ssc338q/libusb/libusb-1.0.a`), found through pkg-config
  (`waybeam-p2p/pc/libusb-1.0.pc`). Without `PKG_CONFIG_LIBDIR` the host's
  libusb headers are picked up, and the cross compiler refuses them.
- **libstdc++ and libgcc** are linked in too, so the binary needs only libc,
  libm and the loader. The split-NOR lean base (OpenIPC/firmware #2918) ships
  no libstdc++, and a dynamic now_link exits 127 there.
- **Don't point the toolchain at `builder/openipc/output/host`**: `builder.sh`
  deletes it on its next run.
- **`NOW_CAMERA=ON`** (the operator, 2026-11-26) builds the camera binary
  without the RTL8812BU and MT7612U backends, linked with LTO and
  `--gc-sections`, and not as PIE (a fixed load address, so no ASLR). The
  MT7612U cannot be the camera anyway (D10); an RTL8812BU camera needs a build
  without the option. The ground build (the default) keeps every backend,
  and on a Linux PC has the PCIe cards too (`NOW_PCIE`).
  Configure stops if the toolchain has no LTO.
- **Measured on the CV610** (OpenIPC `toolchain.hisilicon-hi3516cv6xx`, GCC
  13.3, musl, static libstdc++ and libusb 1.0.27): the stripped now_link drops
  from 3.62 MB to 2.24 MB (−38 %), still needing only `libc.so`. LTO alone
  gave 2.48 MB, `--gc-sections` a further −168 KB, no PIE about −61 KB. It
  runs on the CV610 (BENCH 2026-12-30). With this SSC338Q toolchain it builds
  (2.35 MB, BENCH 2026-12-28); no camera run of that is recorded.
- **Size:** about 3.6 MB stripped (`e91369e`, before `NOW_CAMERA`).

### now_link, CV610 (musl)
The toolchain is `waybeam_venc/toolchain/arm-openipc-linux-musleabi_sdk-buildroot`,
through waybeam-link's `cmake/toolchain-cv610.cmake`. It reads the path from the
environment, so that CMake's compiler checks see it.
```
export WBLINK_CV610_TOOLCHAIN=/home/snokvist/dev/waybeam-coordination/waybeam_venc/toolchain/arm-openipc-linux-musleabi_sdk-buildroot
WL=/home/snokvist/dev/waybeam-link
cmake -S $WL/third_party/libusb-cmake -B libusb-cv610 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=$WL/cmake/toolchain-cv610.cmake -DLIBUSB_BUILD_SHARED_LIBS=OFF \
  -DLIBUSB_BUILD_TESTING=OFF -DLIBUSB_BUILD_EXAMPLES=OFF -DLIBUSB_ENABLE_UDEV=OFF
cmake --build libusb-cv610
# pc-cv610/libusb-1.0.pc:
#   Cflags: -I$WL/third_party/libusb-cmake/libusb/libusb -I$WL/cmake/libusb-include
#   Libs: -L<abs>/libusb-cv610 -lusb-1.0 -lpthread
PKG_CONFIG_LIBDIR=$PWD/pc-cv610 cmake -S . -B build-cv610 -DCMAKE_BUILD_TYPE=Release -DNOW_CAMERA=ON \
  -DCMAKE_TOOLCHAIN_FILE=$WL/cmake/toolchain-cv610.cmake
cmake --build build-cv610 --target now_link
$WBLINK_CV610_TOOLCHAIN/bin/arm-openipc-linux-musleabi-strip -o now_link.cv610 build-cv610/now_link
```
- **Libraries:** it needs only `libc.so` (musl).
- **Size:** 2.34 MB stripped with `NOW_CAMERA=ON` (2026-12-28; 2.24 MB when the option came), 3.62 MB without then (the
  `NOW_CAMERA` note under SSC338Q above).
- **Use a fresh build directory:** one reused from another checkout keeps its
  old source path, and the binary comes out stale.

### now_link, Maruko (SSC378QE, musl)
As for the CV610, with `-DCMAKE_TOOLCHAIN_FILE=$WL/cmake/toolchain-ssc378qe.cmake`,
`WBLINK_SSC378QE_TOOLCHAIN=.../waybeam_venc/toolchain/toolchain.sigmastar-infinity6c`
and the bundle platform `ssc378qe_lean`.
- **No `wbn_osd`:** its `mirgn` backend is the Star6E region ABI, and the
  Maruko's differs. The bundle leaves it and S98 out.
- **The radio is the board's own RTL8812AU** (`0bda:8812`). On some boots its
  second TX chain airs STBC that nothing decodes, until the next reboot
  (BENCH 2026-12-04 Maruko STBC: 0 % for a whole boot, 96 % on the next; a USB 8812AU is
  fine), so the Maruko bundle's `now_link.conf` carries `--no-stbc`. An install keeps
  an existing conf: add it to `ARGS` by hand on an older Maruko install.

### wbn_rc and wbn_osd
The same build directories build them, C only: `--target wbn_rc wbn_osd`.
`wbn_osd` needs its overlay chosen at configure time with
`-DWBN_OSD_BACKEND=mirgn` (SSC338Q) or `hirgn` (CV610); the default, `file`,
draws a PPM on the host. Both load the SoC's SDK with `dlopen` at run time,
so they need only libc and libdl. Strip them as now_link.
- **Size:** wbn_rc about 14 KB, wbn_osd about 84 KB (glibc) or 51 KB (musl),
  stripped.

### wbn_venc
The same build directories again, C only and libc only: `--target wbn_venc`.
- **Size:** 13.7 KB stripped (CV610, musl, 2026-11-27).

### wbn_set
The same again: `--target wbn_set`. It needs no conf (D51).

### The bundles
```
packaging/mkbundle.sh <bin dir> <out dir> <BUILD_PLATFORM>...
packaging/mkbundle.sh bin-ssc338q out ssc338q_lean
packaging/mkbundle.sh bin-cv610 out hi3516cv6xx_lean
```
- `<bin dir>` holds the stripped `now_link`, and `wbn_rc`, `wbn_osd`,
  `wbn_venc` and `wbn_set` when the bundle should carry them; each comes with its init
  script and conf.
- Each command writes `waybeam-now-<git describe>-<first platform>.tar`.

## 3. Flashing a lean camera

Over Ethernet. Serial is not required; connect the console only if the camera
does not come back (SSC338Q ttyS0, CV610 ttyAMA0, 115200).

1. **Back up first.**
   - The raw partitions if there is no backup yet (`cat /dev/mtdN`).
   - Always the overlay: `ssh root@cam 'tar cf - -C /overlay/root .' > overlay.tar`.
   - `fw_printenv`.
2. **Remove overlay copies of image files.** A file in `/overlay/root` hides
   the image's copy after the flash. Check `/usr/bin/waybeam`,
   `/etc/init.d/S95waybeam`, `/lib/modules/` and `/etc/waybeam.json`. venc's
   `/api/v1/set` saves `/etc/waybeam.json` there. Delete them from
   `/overlay/root`, not through `/`: deleting through `/` leaves a whiteout.
3. **Copy the image to `/tmp`** with `scp -O` (SSC338Q: the `-split.tgz`;
   CV610: `fitImage` and `rootfs.squashfs`), and compare `md5sum` with the
   build.
4. **Flash:**
   ```
   # SSC338Q (split NOR: one firmware.bin)
   nohup sysupgrade --archive=/tmp/openipc.ssc338q-nor-lean-split.tgz -z > /tmp/su.log 2>&1 &
   # CV610: run it detached, so a dropped session does not matter
   nohup sysupgrade --kernel=/tmp/fitImage --rootfs=/tmp/rootfs.squashfs -z -f --no_ramfs > /tmp/su.log 2>&1 &
   ```
   - `-z`: no self-update.
   - `-f` (CV610) is required between local builds. Each calls itself
     `local-<date>-build`, and without `-f` sysupgrade prints "Same version,
     nothing to update", **writes the kernel, skips the rootfs and reboots**.
     That looks like a success. The SSC338Q's split path has no version
     check, and there `-f` would only skip the archive's md5 and SoC checks:
     leave it off.
   - `--no_ramfs` (CV610): the hand-off to a RAM root rebooted .181 without
     writing the rootfs or leaving a log; flashing from the running rootfs
     works.
   - Add `-n` only to wipe the overlay on purpose.
   - **Maruko from a classic-layout image:** run the new image's
     `/usr/sbin/sysupgrade` (copied to `/tmp`) with the `-split.tgz`; the old
     one has no split support. The move wipes the overlay, and the board comes
     back with a new MAC, so a new DHCP address.
   - **A bigger rootfs can wipe the overlay even without `-n`** on the split
     layout, where the overlay starts right after the rootfs. Seen on the
     Maruko (2026-12-04: rootfs 512K bigger, overlay reformatted, new SSH host
     keys). Keep the step 1 backup and restore the bundle's files and
     `/etc/dropbear` from it.
   - **SSC338Q: a separate kernel and rootfs are refused** on the split
     layout ("upgrades from firmware.bin … Nothing was written"). Only
     camera-set-2026.11.22 shipped that pair. An SSC338Q from before
     2026.11.22 (fixed slots) is not tested with the split package; .232
     made that move with 2026.11.22's pair.
5. **SSC338Q may not reboot on its own.** During the flash, SSH refuses every
   login while the old system runs on from RAM. Twice .232 needed a power
   cycle on the 2026.11.22 move; the 2026.11.28 split package came back
   alone in about 2 minutes.
6. **After the boot, check the flash, not the reboot:**
   `head -c <size> /dev/mtdblockN | md5sum` against the image file.
   - SSC338Q: `firmware.bin.ssc338q` against `mtdblock2` (the `firmware`
     partition, which the kernel splits into kernel and rootfs).
   - CV610: kernel `mtdblock1`, rootfs `mtdblock2`.

**One-time changes when moving to this set:**
- **The SSC338Q flash layout changes** to upstream's split NOR
  (OpenIPC/firmware #2918). The partitions become firmware, kernel, a rootfs
  sized to the image, and a **10 MB overlay** (`mtdblock5`, was 5.7 MB on
  `mtdblock4`). The first flash across that boundary **loses the overlay**:
  - restore your files from step 1's tar;
  - then `chown -R root:root` them, because a tar unpacked from the host
    leaves uid 1000 and dropbear then refuses `authorized_keys`;
  - the jffs2 warnings at the first mount are the old rootfs bytes, which it
    reclaims.

  CV610 keeps its fixed layout and its overlay.
- **The MAC and IP change once.** At first boot the image replaces the
  bootloader's placeholder MAC (`00:00:23:34:45:xx`) with a generated one and
  saves it in `ethaddr`, so DHCP hands out a new address. Find the camera
  with `nmap -sn` and its MAC; give it a DHCP reservation.
- **Logging in:** with the overlay kept, your own password and key still
  apply. With it lost, log in with the bench password and put your key back
  in `/etc/dropbear/authorized_keys`.

**Restore over serial (SSC338Q, the old fixed layout only).** On the split
layout `mtd2` is the whole firmware partition and this recipe does not apply;
a split-layout restore is not written up yet. At the u-boot prompt
(Ctrl-C at power-on; `bootdelay=0`):
```
setenv ipaddr <cam-ip>; setenv serverip <tftp-ip>
tftpboot ${baseaddr} mtd2.bin; sf probe 0; sf erase 0x50000 0x200000; sf write ${baseaddr} 0x50000 ${filesize}
tftpboot ${baseaddr} mtd3.bin; sf probe 0; sf erase 0x250000 0x800000; sf write ${baseaddr} 0x250000 ${filesize}
sf probe 0; sf erase 0xA50000 0x5B0000
reset
```
**Do not use `run urnor`** on these cameras. u-boot's `rootsize` is 0x500000
(5 MiB) while the partition is 8 MiB, so a rootfs over 5 MiB is written onto
flash that was never erased. Erase 0x800000 explicitly as above, or run
`fw_setenv rootsize 0x800000` first.

## 4. Installing the bundle

```
cat waybeam-now-<ver>-<platform>.tar | ssh root@cam 'mkdir -p /tmp/b && cat > /tmp/b/b.tar && tar xf /tmp/b/b.tar -C /tmp/b && sh /tmp/b/waybeam-now-*/install.sh'
```
- **First install:** when there was no `/etc/waybeam-now/now_link.conf`
  before it and the camera has exactly one RTL8733BU (`0bda:f72b`) or
  RTL8812EU (`0bda:a81a`), `install.sh` writes it to the new conf's
  `ADAPTER` and says so: running the install is the act that configures the
  radio. With none or more than one it says why, and `ADAPTER` is set by hand
  (`lsusb`). An existing conf is never touched, `ADAPTER=""` included (a
  camera kept silent on purpose stays silent across upgrades). The service
  refuses to start while it names no adapter.
- **It ends with what a new camera's owner has to change:** the TX power
  (`TXPWR_QDB=-48`, -12 dB, is the bench's: short range) and the link key (the
  bundle's is published). Both are on the settings page.
- **The default `ARGS`** carry `--psk /etc/waybeam-now/psk --tun`: control
  through the keyed tunnel (camera 10.5.0.1, ground 10.5.0.2).
  A camera takes the air at once by default (D47: no wait, no backoff,
  AIFS 25); where another link uses its channel, add `--shared-channel`
  there. Its ground runs with `--range-km N` (its `--aifs`, 43 and 7
  more for each km), and never with the other two. `--fast-ack` (D48)
  goes on both ends or neither. Update a camera and its ground together:
  a ground set for 10 km or more costs a stock RTL8812EU camera receipts.
- **`S96waybeam-now`** does the following before now_link starts:
  - loads `tun`, which is a module on CV610;
  - refuses to start while `waybeam_hub` runs;
  - restarts now_link 2 s after it exits, on the TX power saved by then;
  - logs only warnings, to `/tmp/now_link.log` (capped).
- **Link id and channel** live in `/etc/waybeam-now/state` (D30).
- **The camera control mode** (`/etc/waybeam-now/wbn_mode.conf`, `MODE=`
  and `UART=`, set from the settings page) decides what the RC relay and the
  OSD run (coordination `specs/cross/2026-11-23-camera-control-modes/`):

  | MODE | `wbn_rc` | `wbn_osd` |
  |---|---|---|
  | `wbnow` | RC from the ground, no UART; draws RC and the link stats (`--osd`) | `wbn_rc`'s screen on 127.0.0.1:14653 only |
  | `fc` | off | the FC's MSP DisplayPort from `UART` |
  | `mixed` | RC to a CRSF device on `UART`; draws RC, link stats and its battery | as `wbnow` |
  | `off` | off | off |
  | `manual` (or no file) | as its own conf says, below | as its own conf says, below |

  `wbn_rc --osd` shows the ground's downlink RSSI and LQ (the LINK_STATISTICS
  frame now-studio appends to its RC, coordination `protocols/crsf-rc.md`),
  the RC rate it measures, sticks and channels 5-8 in microseconds, the
  battery in `mixed`, and a blinking red RC LOST from 250 ms without RC until
  it returns. Without RC it still shows the camera's own facts: UP, the mean
  RSSI it heard from the ground, the link line (`LINK` and the first reason of
  `now_link`'s verdict, red when down, amber otherwise) and the channel, from
  `now_link`'s link report on 127.0.0.1:14654 (WIRE §12); and the
  encoder's fps and Mbit/s from venc's RTP sidecar (port 5602), with no label
  (`100FPS 8.4MBPS`), red `--FPS` when venc goes silent. The link reads down the left (DN, UP, RC, LINK), the
  camera down the right (the video rate, CH, the battery); each item keeps its place and
  reads `--` while unknown, only LINK and RC LOST come and go. Symbols and
  colours assume the Betaflight font the bundle ships. `--no-sticks` leaves
  the stick rows off. `tools/crsf_sim.py <camera>` sends RC and link stats
  like the ground, for the bench. In the modes each conf's
  `ARGS` and `FONT` still apply.
- **With `MODE=manual`, the RC relay and OSD** (`S97wbn-rc`, `S98wbn-osd`) are off until their
  conf names a UART: `/etc/waybeam-now/wbn_rc.conf` and `wbn_osd.conf`,
  `UART="/dev/ttyS2"` on the lean cameras. One UART carries CRSF RC or MSP
  DisplayPort, never both: with both confs on the same UART, the second
  service refuses (at boot `S97` comes first). Both refuse while
  `waybeam_hub` runs.
  - `wbn_rc` takes RC on UDP 14550 from any host unless `ARGS="--bind
    10.5.0.1"` limits it to the tunnel. The FC's own RX-loss failsafe is the
    only failsafe.
  - `wbn_osd` needs the font sheets in `/usr/share/osd/`
    (`font_btfl_hd.png` 24×36 for 720p, which the bundle ships, and
    `font_btfl.png` 36×54 for 1080p, copied by hand); the service refuses
    without the first. It does not send
    `MSP_SET_OSD_CANVAS` unless `--canvas-keepalive` is in `ARGS`: on a
    Betaflight FC not already in HD MSP mode it saves and reboots the FC.
  - `wbn_osd` takes MSP DisplayPort as UDP datagrams instead of a UART when
    `UART=""` and `MSP_UDP` names a port: 14653, as waybeam-hub's MSP
    ingress (`protocols/port-registry.md`). The bytes are the FC's own UART
    stream, split across datagrams any way. Use it when the FC is not wired
    to the camera, e.g. a relay elsewhere or `tools/mspdp_sim.py` on the
    bench. Both set is refused. Any host that reaches the port draws into
    the video unless `ARGS="--bind 10.5.0.1"` limits it to the tunnel.
    `--canvas-keepalive` needs the UART.
  - The services restart a program 2 s after it exits, but never after a
    usage error (exit 2), and **`wbn_osd` never after a death by signal** (an
    overlay owner that crashed leaves the SigmaStar MMU faulting, and a
    respawn would crash the same way). `/tmp/wbn_*.log` says which. A service refuses to start
    while its program runs by hand.
  - Stop sends SIGTERM only and never escalates; it reports a program still
    running after 10 s. `S96waybeam-now` stops the same way.
  - Their counters go to stdout, which the services discard; run the program
    by hand (`--stats-s 2`) to read them.
- **The venc adaptor** (`S97wbn-venc`, ARCHITECTURE D40) runs in every mode
  of `wbn_mode.conf`, `off` included, through the same service script.
  - It keeps venc's `video0.bitrate` at the link's cap: 8000 kbit/s, or
    12000 after the ground set the 12 mode (D39) from its health page. A
    bitrate set by hand on a camera that runs it is put back within 10 s,
    once the link has been up. Until then venc's saved bitrate stands.
  - It holds `outgoing.maxPayloadSize` at the mode's standard, 1400 bytes
    in the 8 mode and 2200 in the 12 mode, from now_link's first statement
    on: another value is put back within 10 s. Each mode's air is counted
    with its size (ARCHITECTURE §3).
  - `/etc/waybeam-now/wbn_venc.conf`: `FEC="auto"` (the default since
    BENCH B3, operator 2026-11-27) turns venc's FEC off once the link has
    been up 10 s and on again when it goes down; `FEC="keep"` leaves it
    alone. The SSC338Q bundle ships `keep`: on Star6E an FEC toggle is an
    IDR, and `auto` toggles at every link flap. `ARGS="--fec-hold-s N"`
    changes the 10 s. `install.sh` keeps a
    camera's existing conf, so a camera installed before keeps its `FEC=`
    line until it is edited.
  - Its writes are live and not saved, but any later save from the settings
    page saves them with it (venc snapshots its whole running config).
  - `now_link.conf` needs no change for it. It logs each write to stdout
    (discarded), and venc going away or refusing to `/tmp/wbn_venc.log`.
  - It starts a venc that died (D40, 2026-12-05): no venc process for 5 s
    while venc's pidfile is there, or (on a Star6E/Maruko image whose venc
    init script writes none, before venc 0.96.10) within 60 s of a restart
    it asked for; at most three times until venc answers again. The start
    (`S95waybeam start`) and its output are logged in
    `/tmp/wbn_venc.log`, and the dead venc's log tail is kept in
    `/var/run/waybeam.log.died` (CV610) or `/tmp/waybeam.log.died`.
    **On the bench, stop venc with `S95waybeam stop`, not `killall`:** a
    venc killed by hand leaves the CV610's pidfile, so the installed venc
    is started again 5 s later (and a hand-run venc started after that
    then refuses to start as a second instance).
- **The settings page** is the camera's own address: `http://10.5.0.1/`
  through the tunnel, or its LAN address on the bench. The bundle's
  `/usr/share/www/dashboard.html` replaces venc's built-in page (venc serves
  that file at `/` when it exists; `install.sh --remove` brings venc's page
  back). It has five cards:
  - **Video:** the presets 1080p60, 1080p94, 720p94, 720p100 and 720p50,
    applied through venc's own API. 94 fps is for a 100 Hz VRR ground display
    (venc 0.93.0, IMX662 mode 5), where 100 fps sits at the panel's ceiling.
    720p50 is for a low bitrate, which still needs about 10 datagrams a frame
    for FEC; on the CV610 it keeps the 100 fps readout (venc 0.94.0, IMX662
    mode 6). Where venc has `video0.lowLatency` (0.91.0 and later, CV610
    only), every preset turns it on: about 18 ms sooner at 1080p60 and 10 ms at
    720p100 (coordination `specs/cross/2026-11-24-cv610-subframe-pipeline/`).
    1080p90 is gone: low latency doesn't help it, and 1080p60 replaces it. The page picks the sensor mode from `/api/v1/modes` (16:9,
    at least the size, fps in range), because venc's automatic pick takes a
    2952x1656 crop for 1080p60 on the imx415. venc takes one restart-class
    field per request and restarts for each: about 3 s per field on CV610,
    14.5 s on SSC338Q; fps alone is live on SSC338Q. A preset the sensor
    cannot do is greyed out.
  - **When the radio cannot keep up** (D37), venc's
    `outgoing.allowUnixEncoderStall`, one more venc restart:
    - **Stall drain FPS decimation** (on): the encoder waits for the radio and
      drops whole frames before encoding them. The frame rate falls; no frame
      is damaged.
    - **Frame drop on stall** (off, venc's default): venc waits up to 2 ms
      per datagram, then drops the rest of the frame. Most waits end in time,
      so the frame rate still falls; cut frames show as damage.

    Both rest on `now_link` holding its video socket, which it makes 48 deep
    (about 65 ms at 8 Mbit/s, 2.4-4 frames at 1080p60).
  - **Transmit power:** the camera's own, 5 to 100 % of its chip's default
    (90 and 100 % in yellow), saved as `now_link.conf`'s `TXPWR_QDB`
    (10·log10(p/100) dB in quarter dB; 100 % is 0), and applied live through
    `now_link`'s `POST /txpwr` on 127.0.0.1 (D43); only a `now_link` older
    than that is restarted instead, 2 s later. A hand-set value that is no
    step shows in dB. **Auto** (`TXPWR_QDB="auto"`, D52) turns it down
    while the ground hears the camera well and up to the limit
    (`TXPWR_MAX_QDB`, set on this page only) when it does not. Both ends need
    D52: an older ground does not say how well it hears, and auto then stays
    at the limit. The ground sets its own on its side (now-studio's
    Settings › Ground, or `POST /txpwr` on its health page).
  - **Link mode:** 4, 8 or 12 Mbit/s, Auto 50 or Auto 60 (D39, D44, D46; 4 is the range mode; Auto 50 the default), saved as
    `now_link`'s own `state/cap` and applied live from the next frame
    (`POST /mode` on 127.0.0.1, D43); the ground follows from the camera's
    link headers. An older `now_link` is restarted instead. The ground can
    also switch it live from its health page.
    - **The range mode** sends everything one rate slower (MCS1, RC at
      MCS0) with datagrams sized for 12 video packets a frame at venc's
      FEC parity (833 bytes at venc's default 25 %) and, with
      `FEC="auto"`, venc's FEC always on. `wbn_venc`
      holds venc to 50 fps while it is on: on the CV610 it pins the 50 fps
      sensor mode (venc 0.94.0 and its `libsns_imx662.so`), a venc restart of
      about 3 s, and puts venc's own sensor mode back (kept in
      `state/venc_mode`, so a reboot in between is fine) when the link
      leaves the mode; otherwise it never touches the sensor mode. A video
      preset applied in the range mode is put back to 50 fps within about
      13 s. On the SSC338Q it holds 50 fps
      without changing the sensor mode where that mode allows it (D44).
    - **Both ends need D44:** an older ground does not offer the range mode,
      and if the camera's page sets it, that ground keeps its receipts at
      MCS2 and its RC at MCS1, so the link has no more reach toward the
      camera.
  - **Video FEC:** Auto (`wbn_venc.conf` `FEC="auto"`: venc's parity while
    the link is down, off once it has been up 10 s), Always on or Off
    (`FEC="keep"`, then the page sets venc's own `outgoing.fec`). Shown only
    when `wbn_venc` is installed.
  - **Recording:** Start / Stop recording to the SD card, and "Record from
    power-on" (`wbn_venc.conf` `RECORD_BOOT="yes"`: at each boot
    `S99wbn-settings` waits up to 30 s for the card and venc, asks venc to
    record and logs one line to syslog). The card is the first FAT mount
    under `/mnt` (`/mnt/sda1` on .142, whose slot is a USB reader on the
    radio's hub; `/mnt/mmcblk0p1` on a board slot), so venc's own
    `record.dir` / `record.enabled` are not used. venc writes `rec_*.ts`
    (MPEG-TS, playable up to the last write after a power cut), a new file
    every 300 s or 500 MB, and stops by itself when the card is full; the
    page polls venc's `record/status`. FAT32 only: the kernel has no exFAT.
    A card put in while the camera runs is found at the next boot.
  - **Link key:** paste a key, type a passphrase, or generate one in the
    browser. A passphrase (8 to 63 printable ASCII characters, as WPA2) makes
    the key recreatable anywhere, like an ELRS binding phrase:
    `printf 'waybeam-now:%s' "$PHRASE" | sha256sum | cut -c1-32`. An app that
    makes keys checks itself against `tests/data/phrase_keys.txt`. The phrase
    is the link's whole secret (it authenticates control, D29, and can be
    tried offline against one recorded control frame), so make it long or
    use several random words. The page shows the key before sending; the
    camera never sends a key back. The link drops 2 s
    later until the ground holds the same key.
  - **Control mode:** Waybeam-now, Flight controller, Mixed or Disabled
    (above); the UART for the last two (the kernel console is not offered);
    "RC only through the tunnel" (`--bind 10.5.0.1` in `wbn_rc.conf`
    `ARGS`); "Show sticks on the OSD" (`--no-sticks` there when off: an
    older `wbn_rc` refuses that option, so switch it back on before going
    back to one); and each service's state and last start message. Applying stops
    both services and starts them in the new mode. `manual` is shown, not
    offered: it is set by hand.
  - The key, the TX power, the link mode, FEC, recording and the control mode go through `S99wbn-settings`: busybox `httpd` on
    **:8096** running one CGI (`/usr/share/wbn/www/cgi-bin/settings`). There
    is no login, as with venc's API: the tunnel key is the boundary. A change
    is accepted only from the camera's own page (Origin or Referer), opened by
    its IP address or a `.local` name (a rebound DNS name is refused), every
    value is checked against a fixed pattern, and only `MODE=` / `UART=` of
    `wbn_mode.conf`, `ARGS=` of `wbn_rc.conf`, `TXPWR_QDB=` of
    `now_link.conf` (an integer from −127 to 0, or `auto`, D52), its `TXPWR_MAX_QDB=` (the same,
    or empty: no limit, D52), `FEC=` and `RECORD_BOOT=` of
    `wbn_venc.conf` (`auto` or `keep`; `yes` or `no`), `state/cap` (8000,
    12000, 4000, auto or auto60) and the key file are written. Recording itself is venc's API on
    127.0.0.1.
- **Settings from the ground** (`S97wbn-set`, ARCHITECTURE §14): `wbn_set`
  runs in every mode and applies them through the same CGI, from 127.0.0.1's
  own origin. Without it a ground sees no `set` in `/live`.
- **Before a bench run by hand,** stop the service
  (`/etc/init.d/S96waybeam-now stop`), and pass the run its own `--state`
  directory in `/tmp`.
- **The ground** (the dev host):
  ```
  sudo timeout -k 2 <s> now_link --adapter 0e8d:7612@1-3 --role 1 --channel <ch> --link-id <id> \
    --psk ~/.config/waybeam-now/psk --tun --txpwr-qdb -80 --video-out udp://127.0.0.1:5600
  ```
- **The viewer on the dev host** (RTP H.265 and Opus on UDP 5600; split by
  payload type, 97 video and 98 audio):
  ```
  gst-launch-1.0 -q udpsrc port=5600 buffer-size=4194304 \
    caps="application/x-rtp,media=video,clock-rate=90000,encoding-name=H265" \
    ! rtph265depay ! h265parse ! vulkanh265dec ! vulkandownload ! videoconvert ! autovideosink sync=false
  ```
  - Hardware decode is Vulkan Video on the Radeon 760M; `avdec_h265
    max-threads=4` decodes in software.
  - Kill the viewer with `pkill -x gst-launch-1.0`.

**Space.** The overlay holds now_link (3.2–3.6 MB raw, about 1.6–1.8 MB on
jffs2, which compresses; pages are unpacked only as they load) plus the
configs.
- SSC338Q: about 2.4 MB used of 10 MB.
- CV610: about 2.2 MB of 5 MB. Old copies left beside the programs add to it:
  .142 has 3.2 MB used, and there the installer overwrites `now_link` in place,
  for lack of room for two (BENCH 2026-12-30). Keep the power on meanwhile.

## 5. The release

**A release is a tested set**, named for the set rather than for one
component. The first is `camera-set-2026.11.22`. Its notes pin the builder,
waybeam_venc, waybeam-now and upstream OpenIPC/firmware commits, and the bench
runs that tested it.

| Asset | Contents |
|---|---|
| `openipc.ssc338q-nor-lean-split.tgz`, `firmware.bin.ssc338q` | the SSC338Q lean image (2026.11.22: `uImage.ssc338q`, `rootfs.squashfs.ssc338q`) |
| `fitImage`, `rootfs.squashfs` | the CV610 lean image |
| `firmware.bin` | CV610 FIT and rootfs packed (§2: not for raw writes) |
| `openipc.ssc378qe-nor-lean-split.tgz` | the Maruko lean image (`firmware.bin.ssc378qe` inside, split NOR; from camera-set 2026.12.13) |
| `openipc.*.tgz` | builder's own archives of the same images |
| `waybeam-now-<ver>-ssc338q_lean.tar`, `waybeam-now-<ver>-hi3516cv6xx_lean.tar`, `waybeam-now-<ver>-ssc378qe_lean.tar` | the bundles (SSC338Q, CV610, Maruko) |
| `MD5SUMS` | every asset |

- **Copies go on the page, not links:** builder's and venc's own release pages
  each hold one rolling build, so a link would not stay pinned.

**The shared key.** Every bundle carries the same `psk`, and with it anyone
holding a bundle can join the link and reach the camera's IP stack. Together
with the bench root password, that is a bench default, not a flight setup.
Before flight, put a fresh key of 32 hex digits (16 bytes) in `/etc/waybeam-now/psk` (mode 0600)
on the camera and in the ground's `--psk` file. The bundle never overwrites
the key.

**Bundle rules** (one shape for every repo):
- **Format:** a plain `tar` (busybox tar has no `-z`), files at their rootfs
  paths, plus `MANIFEST` (version, allowed `BUILD_PLATFORM`s, sha256 and size
  per file).
- **`install.sh`,** run from `/tmp`, re-runnable:
  1. refuse unless `uname -m` is `armv7l` and `BUILD_PLATFORM` is allowed;
  2. check every sha256;
  3. check free space on `/overlay`, with a margin (a full overlay once left
     truncated binaries on .232);
  4. stop the service; for each file, copy to `f.new`, check it, and `mv` it
     over. Only when there's no room for both copies, truncate the old one
     first (`: > f` frees blocks when `rm` of a running binary cannot);
  5. never overwrite an operator config or the key.

  Going back to a version without `wbn_set`: run the newer bundle's `--remove`
  first, or it stays (harmless).
  `install.sh --remove` deletes what MANIFEST lists and leaves the configs,
  the key and the state directory. `ROOT=<dir>` installs under a directory on
  the host, as a test.
- **One radio owner.** waybeam-now, a standalone waybeam-link and the hub with
  its in-process link all claim the same USB adapter. Each init script refuses
  to start while another owner runs (`pidof`, never `ps | grep`).
- **Logs go to `/tmp`,** never the overlay.

**Known issue (2026-11-22, to troubleshoot):** at 8000 kb/s, CV610's
RTL8733BU on ch 44 loses some video. Over 65 s, FEC rebuilt 19 blocks and
failed on 4, and 155 video packets expired on the camera. The same pairing
at 2600 kb/s lost nothing (BENCH 2026-11-22, the first CV610 runs).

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
| Stock and venc sensor drivers disagree on mode indices | the SSC338Q image builds venc's drivers and installs them over the stock names | §1 |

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
