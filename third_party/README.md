# Vendored third-party trees

These are plain-tree copies, not submodules. **Never edit vendored code.**
Build and portability issues are handled from the top-level
`CMakeLists.txt`. To update a tree, re-copy a newer one and update the row
below in the same commit.

| Tree | Upstream | Vendored commit | Local delta |
|---|---|---|---|
| `devourer/` | https://github.com/snokvist/devourer, branch `feature/j1-ac-queue-rx-filter` (snokvist/devourer#6, onto `vendor/waybeam-now-c15672a`; a fork of https://github.com/OpenIPC/devourer) | `661170f` (2026-11-21) = upstream `c15672a` + 4 commits | The fork's AC-queue knobs (`1987c10`, `551df91`), plus Jaguar1 (`fd844b9`, `661170f`): `data_on_be` and `ac_lifetime_us` on the RTL8812AU (no `be_fast_retry` there), descriptor BMC from addr1, and the `drop_ctrl` / `own_addr_only` RX filters (RCR_ACF/ADF cleared). Copied without `reference/` and `.gitmodules`. |
| `lodepng/` | https://github.com/lvandeve/lodepng | `7b2893e` (2026-11-02, version 20261102) | None. `lodepng.cpp` renamed `lodepng.c`, as its header says for C; only `lodepng.c`, `lodepng.h` and `LICENSE` copied. Built decode-only (`LODEPNG_NO_COMPILE_ENCODER`) for wbn_osd's font sheet. zlib licence. |

**Why the fork (operator, 2026-11-20).** The redesign (`docs/ARCHITECTURE.md`
D20) bounds stale video in the chip with those three knobs, measured on all
four target chips (`docs/BENCH.md`). Fixes go on the fork first, then here as
a recorded bump. **Nothing goes upstream to OpenIPC/devourer** until the
whole solution is tested and verified on all four chips and the operator
says so; it then goes as one complete change, and this row returns to plain
upstream.

**History.**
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
