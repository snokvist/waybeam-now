# Vendored third-party trees

These are plain-tree copies, not submodules. **Never edit vendored code.**
Build and portability issues are handled from the top-level
`CMakeLists.txt`. To update a tree, re-copy a newer one and update the row
below in the same commit.

| Tree | Upstream | Vendored commit | Local delta |
|---|---|---|---|
| `devourer/` | https://github.com/OpenIPC/devourer | `d76fb90` (2026-11-24) | **Temporary, since 2026-12-19:** the change of OpenIPC/devourer #621 (open, head `b1a44c1`), 16 files, see below. Copied without `reference/` and `.gitmodules`. |
| `lodepng/` | https://github.com/lvandeve/lodepng | `7b2893e` (2026-11-02, version 20261102) | None. `lodepng.cpp` renamed `lodepng.c`, as its header says for C; only `lodepng.c`, `lodepng.h` and `LICENSE` copied. Built decode-only (`LODEPNG_NO_COMPILE_ENCODER`) for wbn_osd's font sheet. zlib licence. |

**The fork is retired (2026-11-24).** The redesign (`docs/ARCHITECTURE.md`
D20, D24) needed three AC-queue knobs and two RX filters that upstream lacked,
so from 2026-11-20 this tree came from the snokvist fork. All of it is now
upstream (OpenIPC/devourer #595, #598, #599, #600, #601), and this row is plain
upstream again.

**A temporary local delta (2026-12-19, operator).** The access settings and
the ACK rates (`docs/ARCHITECTURE.md` D47, D48) need driver options that
are upstream only as OpenIPC/devourer #621, open and unreviewed. So that
they can ship before it merges, this tree is `d76fb90` with that PR's
change applied: the same added and removed lines as `ae18ffe..b1a44c1`,
in 16 files (`src/AcTxQueue.h`, `AdapterCaps.h`, `DeviceConfig.h`, the
three Jaguar devices, `rtl8733b`, five files under `src/mt7612u/`,
`examples/common/caps_event.h` and `env_config.cpp`, `docs/logging.md`,
`tests/ac_tx_queue_selftest.cpp`). It is the tree every bench run and walk
of D47 and D48 used, on the cameras and the Steam Deck since 2026-12-17.
It is not #621's head itself: that sits nine upstream commits past
`d76fb90` (132 files), none of which has run on this link.

**When #621 merges:** re-copy the tree from the merged upstream commit as
a recorded bump, put this row back to "None", and run the smoke a bump
gets. If review changes an option's name or behaviour, `src/radio.cpp`
follows in the same change.

**History.**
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
