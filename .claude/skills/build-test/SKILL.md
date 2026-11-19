---
name: build-test
description: Configure, build and unit-test waybeam-now with filtered output. Use after any change to include/, src/, tests/ or CMakeLists.txt, and before every commit or PR.
user-invocable: true
allowed-tools: Bash
---

# Build and test

Run these as separate commands and stop at the first failure.

1. Configure (only if `build/` is missing or `CMakeLists.txt` changed):
   ```bash
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON 2>&1 | grep -E 'Error|error' | head -20
   ```
2. Build. Warnings outside `third_party/` count as failures:
   ```bash
   cmake --build build 2>&1 | tee build/build.log | grep -E 'error' | head -30; grep 'warning:' build/build.log | grep -v /third_party/ | head -30
   ```
   Pass: no error lines and no non-vendored warnings. Don't pipe the build
   through `tail` and read its exit code: the pipe hides it.
3. Test:
   ```bash
   ctest --test-dir build -L now --output-on-failure 2>&1 | tail -15
   ```

Report the pass/fail line per suite (`wire: 20/20 passed`) and the first
failing CHECK verbatim. Don't paste passing output.

If a header-only change does not seem to take effect, check that the test
binary was rebuilt (`ls -l build/*_test`) before you trust a green run.
