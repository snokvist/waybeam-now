# Vendored third-party trees

These are plain-tree copies, not submodules. **Never edit vendored code.**
Build and portability issues are handled from the top-level
`CMakeLists.txt`. To update a tree, re-copy a newer one and update the row
below in the same commit.

| Tree | Upstream | Vendored commit | Local delta |
|---|---|---|---|
| `devourer/` | https://github.com/OpenIPC/devourer | `3855c89` (master, 2026-11-14, #580) | None. Plain upstream (`git archive`), `reference/` and `.gitmodules` excluded. |

**History.**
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

Build integration: `CMakeLists.txt` adds the tree with
`add_subdirectory(... EXCLUDE_FROM_ALL)` and force-sets the chip groups.
devourer's own selftests are registered but never built here.
`-DNOW_DEVOURER_DIR=<path>` swaps in another devourer checkout.
