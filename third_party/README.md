# Vendored third-party trees

These are plain-tree copies, not submodules. **Never edit vendored code.**
Build and portability issues are handled from the top-level
`CMakeLists.txt`. To update a tree, re-copy a newer one and update the row
below in the same commit.

| Tree | Upstream | Vendored commit | Local delta |
|---|---|---|---|
| `devourer/` | https://github.com/OpenIPC/devourer | `fbc4dee` (2026-12-31) | None. Copied without `reference/` and `.gitmodules`. |
| `lodepng/` | https://github.com/lvandeve/lodepng | `7b2893e` (2026-11-02, version 20261102) | None. `lodepng.cpp` renamed `lodepng.c`, as its header says for C; only `lodepng.c`, `lodepng.h` and `LICENSE` copied. Built decode-only (`LODEPNG_NO_COMPILE_ENCODER`) for wbn_osd's font sheet. zlib licence. |

**The fork is retired (2026-11-24).** The redesign (`docs/ARCHITECTURE.md`
D20, D24) needed three AC-queue knobs and two RX filters that upstream lacked,
so from 2026-11-20 this tree came from the snokvist fork. All of it is now
upstream (OpenIPC/devourer #595, #598, #599, #600, #601), and this row is plain
upstream again.

**History.**
- **2026-12-31, night: plain upstream `fbc4dee`,** one commit on (#702, ours). No
  option `src/radio.cpp` sets changed its name. What reaches us:
  - **RTL8812CU, RTL8822CE, RTL8812EU whose EFUSE has no crystal code of its own:** a
    start loads the vendor's default, 0x3F. Before, the crystal stayed where the last
    program had left it. An RTL8812CU or RTL8822CE with Bluetooth on the chip is left
    as it was. A module that has a code loads that one, as since `1733d80`: both of
    ours on the bench do (0x27 and 0x2b).
  - The other chips: no change.
  - devourer includes the flat `<libusb.h>` only; pkg-config's path has it.
- **2026-12-31: plain upstream `1733d80`,** seven commits on. No option
  `src/radio.cpp` sets changed its name. What reaches us:
  - **RTL8812CU, RTL8822CE, RTL8812EU: a start loads the module's own crystal code
    from the EFUSE (#697, ours).** Before, the crystal stayed where the last program
    had left it; after a replug it is probably that same code anyway. It can be the
    worse one for a pair: upstream met one that was deaf with it at 5 MHz.
    Upstream did not run it on an RTL8812EU; for ours see BENCH.md, 2026-12-31.
  - RTL8812BU: a start is about 0.3 s shorter (#698, ours; BENCH.md, 2026-12-31).
  - RTL8733BU, MT7612U, MT7921, MT7922: no change, so none for a CV610 camera with
    an RTL8733BU.
  - RTL8812AU: no change while the crystal is not tracked (#695, #700).
  - Not used here yet: a crystal tracker that works over USB (#695, #696, #700,
    ours). The draft of the 10 MHz mode uses it.
  - devourer itself takes a host project's own libusb now (#699, ours); our
    CMakeLists still asks pkg-config for one.
- **2026-12-30, evening: plain upstream `d1c7080`,** three commits on, for the bad
  starts of the RTL8822CE. No option `src/radio.cpp` sets changed its name. What
  reaches us:
  - **RTL8822CE, RTL8812CU: against the bad starts (#693, ours).** A bring-up ends
    with one more RX DC calibration. Next to a strong sender no bad start was seen
    with it in 380 and 83, against 24 of 487 and 3 of 45 without (BENCH.md,
    2026-12-30, with the limits: other runs, and none cured under `now_link` that
    came by itself). By #693 a start takes 11 to 13 ms longer over USB, 2 on PCIe.
  - RTL8812EU: no change. The calibration is the 8822C die's only.
  - RTL8812BU: no change at 20 MHz. At 40 and 80 MHz it now hears narrower frames
    too (#692); we do not use those widths.
  - RTL8733BU: a comment only (#691).
  - Not used here: the RTL8821CS over SDIO (#692).
- **2026-12-30: plain upstream `001e0f7`,** ten commits on, for #120. No option
  `src/radio.cpp` sets changed its name. What reaches us:
  - **RTL8822CE: the steady loss of #120 is gone (#689):** 0 of 73 241 frames in
    six starts, against 33 of 24 382 in two before. Its bad starts are not
    (BENCH.md, 2026-12-30).
  - RTL8812BU, RTL8812CU, RTL8812EU, RTL8822CE: they no longer hold back their own
    sending for 3.2 ms in every 102.4 ms (#689). Upstream measured 3 % more frames
    in a flood on the first two; the other two are unmeasured there.
  - RTL8733BU: the same (#687), so a camera's video no longer waits there.
    Upstream's measurement, not ours: no camera has run this tree here.
  - RTL8812AU: never had that pause; no change of behaviour.
  - RTL8812BU: a calibration whose coex mailbox stays busy waits 5 ms a time, not
    up to 30 000 reads (#677). It then fails, as it did after the long wait.
  - MT7921, MT7922: each frame in flight has its own record (#674). It matters with
    more than eight peers, or if the chip never gives a frame back; we have one
    peer.
  - Not used here: the RTL8733B's hardware beacon, TSF write and beacon steers
    (#681), and the RTL8812BU's fix after 5 and 10 MHz channels (#680). Off: SDIO
    (#678, #683) and the MT7921AU over USB (#676).
- **2026-12-28: plain upstream `bb6fb56`,** eight commits on, for the MT7921 and
  MT7922 as the ground (#127): with `NOW_PCIE` this tree has their backend (#660)
  and its ACK and TX reports (#664), so no other devourer is needed. No option
  `src/radio.cpp` sets changed its name. What else reaches us:
  - **RTL8812CU and RTL8822CE: louder at the same setting (#658, ours),** 1 to
    12 dB more as received with STBC, which is what we send, on the two cards
    measured and on top of #645's change. Both antennas now send an STBC frame, and
    the card's own trims from the efuse apply, with STBC or without.
    - At the default level it brought no clear gain in frames received; on channel
      48 one of the RTL8822CE's two receivers got 5 points fewer in two starts, and
      91 and 86 % in two later ones (91 % before). The RTL8822CE gains from 1.5 dB
      above that level on channels 36 and 48, from 3 dB on 161; the RTL8812CU only
      at 6 dB, on 161.
    - The second antenna alone adds up to 3 dB in all. What the trims add was not
      measured at the antenna socket, nor were heat and current. Set
      `TXPWR_MAX_QDB` again if it is there for heat or a legal limit.
    - A bring-up reads the efuse once more; if that fails it takes a second longer
      and nothing is trimmed.
  - RTL8733BU: its code now serves an SDIO variant too (#666, #670). On USB the
    steps are the same by reading; not run on one here.
  - RTL8812BU, RTL8812EU, RTL8812AU, MT7612U: no change of behaviour. Shared by
    all: the stop flag is atomic, and a TX report's count is finished when its
    receiver throws.
  - Compiled in but not called: the RTL8733B's SDIO steps, and with `NOW_PCIE` a
    program of one's own on the PCIe cards (#665). Off: the SDIO transport, the
    MT7921AU over USB (#659).
- **2026-12-26: plain upstream `14b1642`,** nine commits on. No option
  `src/radio.cpp` sets changed its name. What reaches us:
  - **RTL8812CU and RTL8822CE: another power on 5 GHz at every setting (#645,
    ours).** The level comes from the card's efuse, less 6 dB, in place of a flat
    index of 40. On the two cards measured that is 2 to 5 dB more as received
    (BENCH.md, 2026-12-24), up to 7.5 dB on one antenna by the numbers; a module
    calibrated below index 64 gets quieter. Offsets count from the new level:
    - The cameras' `TXPWR_QDB=-48` was the lowest index on an RTL8812CU. On the
      one measured it is now up to 5.5 dB above that.
    - `TXPWR_MAX_QDB` lets that much more through. Set it again if it is there
      for heat or for a legal limit: the driver knows no regulatory limits.
    - Automatic power goes down to -52, which is no longer the lowest index
      either. From about -80 down nothing changes.
    Heat and current at the new level are not measured.
  - RTL8812BU: the calibration waits for the synthesizer (#651) and runs again
    on a change of band (#650). We tune 5 GHz only, so the second does not run.
  - RTL8812CU, RTL8812EU, RTL8822CE: the coex thread's firmware commands no
    longer get lost when the mailboxes are out of step (#646, #655). A start
    waits for them: about 0.1 s on an RTL8812CU, 0.4 s at most. On the RTL8812BU
    only the firmware's channel switch uses them, which is off here.
  - RTL8812BU: a second bring-up on one object no longer ends the process, and
    one under a running RX loop throws (#648). `bring_up` runs once per object.
  - RTL8822CE: a card whose bus mastering cannot be turned off is a fault
    (#641); the RX ring can be read in place (#642, for fpvNOW's receiver).
  - Not used here: the USB 3 switch for the RTL8812BU (#649, off by default).
  - Not on air yet with this tree (built, and `ctest -L now` 32 of 32).
- **2026-12-24, evening: plain upstream `92cab87`,** four commits on, all ours,
  for a PCIe card as the adapter (`NOW_PCIE`, #115): an RTL8822CE without an
  IOMMU (#633), its stop (#635), and a queued frame that no longer counts as a
  failed send (#638). For USB adapters only comments changed (#637), and one
  Jaguar3 stop step that is skipped off PCIe (#635).
- **2026-12-24: plain upstream `20eb5c0`,** seven commits on, for #630. No
  option `src/radio.cpp` sets changed its name. What reaches us:
  - RTL8812BU: a register write that stores the wrong value no longer sticks
    (#630, ours). That fault left a link silent or deaf until a restart. A full
    channel change reads its writes back, so it takes longer: 25 to 39 % on
    USB 2, measured by upstream's maintainer.
  - RTL8812BU: the chip is powered down when the program ends (#624). Before,
    it stayed up until the next start.
  - RTL8812AU: the power-off follows the kernel driver's (#627).
  - Not used here: RSSI of CCK frames on the RTL8812AU (#629, 2.4 GHz), the
    PCIe fixes for the RTL8822CE (#632, PCIe is off in our build), and the
    RTL8852C (#619, #620, off).
- **2026-12-20: plain upstream `fd9bdaf`,** the merge of OpenIPC/devourer #621
  (the access settings and ACK rates, D47 and D48). From 2026-12-19 until then
  this tree was `d76fb90` with that PR's change at `b1a44c1` applied, so that
  they could ship before it merged. No option `src/radio.cpp` sets changed its
  name. What reaches us beyond #621:
  - Review changes to #621: an MT7612U whose power-on access word cannot be
    written warns instead of failing the bring-up when no access setting was
    asked for; a `response_rates` set with no OFDM rate is refused (ours,
    0x111 and 0x011, have one).
  - RTL8812BU: a channel change across bands re-applies the antenna switch and
    RF18's band bits (#612, #615); we tune 5 GHz only.
  - MT7612U: the USB transport moved to `src/mt76usb/`, shared with the new
    MT76x0U backend (off here); a received frame whose length does not fit its
    transfer is dropped, not trimmed; a late MCU reply no longer spends the
    wait of the next command (#611, #617).
  - Jaguar3: a busy-airtime reading, a run-time IGI floor and the TX queue's
    free pages (#603, #609, #610); none is used here.
  - Smoke: RTL8812BU to RTL8812BU only (BENCH.md, 2026-12-20).
- **2026-11-24: plain upstream `d76fb90`.** Against the fork's `661170f`, no
  API used by `src/radio.cpp` changed. Behaviour that reaches us: each
  bulk-OUT endpoint gets its `clear_halt` on first use (the BE endpoint that
  `data_on_be` uses did not before); the knobs apply only where the chip
  supports them, and new caps say so (`tx_ac_lifetime_ok`,
  `tx_be_fast_retry_ok`, `rx_mac_filters_ok`); the RTL8812AU keeps RCR_ADF
  (the fork cleared it), so `own_addr_only` may no longer drop other
  stations' unicast there: the link address check still drops it, but it
  would load the host and the scan's occupancy, which `radio.cpp` labels
  group-only for this chip. Measured: no change, 80 frames/s on both trees
  (BENCH.md, 2026-11-24). The RTL8812AU also logs once at bring-up that
  `be_fast_retry` does not apply there.
- **Bumped on 2026-11-21 to `661170f`** (the operator: the RTL8812AU as a camera, its RX filters and TX reports). Only Jaguar1 and the shared `RtlAdapter::send_packet_ep` changed; the other backends are byte-identical. Bench: `docs/BENCH.md`, "RTL8812AU as the camera".
- **First pin: `182e344`** (2026-10-31, #510), the commit every design-doc
  citation was checked against and the one waybeam-p2p's bench proved.
- **Bumped on 2026-11-20 to `3855c89`,** upstream master at the time, 62
  commits on, at the operator's request.
- **What the delta touched in our dependencies, 4 commits:**
  - `3d92c86`: the 8733B routes each QSEL to its own bulk-OUT endpoint
    (MGMT stays on the first, so unchanged for us). It also documents the
    data-queue TXOP pacing.
  - `7c903c2`: 8733B, a refused 40 MHz frame is named.
  - `d9f757f`: the RTL8822BE PCIe variant of Jaguar2.
  - `c39b99b`: Kestrel/PCIe beacon contracts.
  - No API change reached `src/radio.cpp`.
- **Smoke after the bump, RTL8733BU ↔ RTL8812BU at 500 frames/s each way:**
  - Link up both ways, and 0 lost from the 8812BU.
  - The 8733BU→8812BU direction lost about 31 of 5265, in two bursts
    during heavy interference (334 and 639 Retry copies/s at the receiver).
  - That is not separated from the bump by one run
    (`bench/logs/2026-11-20-smoke-devourer-3855c89/`).
- **devourer #582** (8822B RF18 width re-latch) is still open.
- **2026-11-20: vendored from the snokvist fork at `4e3b65b`** (upstream
  `3855c89` plus the AC-queue knobs), for the redesign.
- **2026-11-21: bumped to the fork's `2d54fec`** (operator), four files:
  `src/TxAggPlan.h`, `src/jaguar2/RtlJaguar2Device.cpp`,
  `src/jaguar3/RtlJaguar3Device.cpp`, `tests/txagg_selftest.cpp`. A frame
  whose bulk-OUT transfer was an exact bulk-size multiple never aired
  (`docs/BENCH.md`, 2026-11-21). The pin is on the fork PR's branch; move it
  to `feature/ac-queue-fast-retry` once that PR merges.
- **2026-11-21: re-vendored on upstream `c15672a`** with only the two
  AC-queue commits on top. Upstream now carries the bulk-multiple pad
  (#592), the boundary follow-ups (#594) and the RX filter switches (#595),
  so the fork's own pad commit is gone. What reaches us: the RX filters
  (on in `now_link`, ARCHITECTURE D24); Jaguar3 `send_built_block` re-pads
  a block sent alone; Kestrel ZLPs (not built here); no API change in
  `src/radio.cpp` beyond the two new `rx` fields. snokvist/devourer#5 is
  closed.

Build integration: `CMakeLists.txt` adds the tree with
`add_subdirectory(... EXCLUDE_FROM_ALL)` and force-sets the chip groups.
devourer's own selftests are registered but never built here.
`-DNOW_DEVOURER_DIR=<path>` swaps in another devourer checkout.
