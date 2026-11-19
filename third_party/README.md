# Vendored third-party trees

These are plain-tree copies, not submodules. **Never edit vendored code.**
Build and portability issues are handled from the top-level
`CMakeLists.txt`. To update a tree, re-copy a newer one and update the row
below in the same commit.

| Tree | Upstream | Vendored commit | Local delta |
|---|---|---|---|
| `devourer/` | https://github.com/OpenIPC/devourer | `182e344` (master, 2026-10-31, #510) | None. Copied from waybeam-p2p's vendored tree (same commit, plain upstream). `reference/` and `.gitmodules` excluded. |

The design docs cite devourer at `182e344`, and waybeam-p2p's bench proved
it there. That is why this pin was chosen. Upstream master was 62 commits
ahead on 2026-11-19 (`3855c89`). Bumping is a separate, recorded decision:
check the delta for 8733B / Jaguar2 8822B / ACK-responder changes first.
devourer #582 (8822B RF18 width re-latch) was open on that date.

Build integration: `CMakeLists.txt` adds the tree with
`add_subdirectory(... EXCLUDE_FROM_ALL)` and force-sets the chip groups.
devourer's own selftests are registered but never built here.
`-DNOW_DEVOURER_DIR=<path>` swaps in another devourer checkout.
