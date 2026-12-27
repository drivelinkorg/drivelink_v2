# Adding a main-controller target

A new MCU family or board target shares the repo's pure libraries (`protocol/`,
`hwcaps/`) and reuses peripheral IP drivers under `firmware/platforms/`.
This checklist keeps every target's flash/RAM map single-sourced, its build
free of warnings in CI, and its checks and notices registered.

## 1. Hardware capabilities & vendored SDK

- [ ] Add the MCU and board definitions under `hwcaps/defs/mcus/` (with its
      [drive levels](../tools/hwcaps/README.md#the-drive-key)) and
      `hwcaps/defs/boards/`, then run `python tools/hwcaps/gen.py` and
      `python tools/hwcaps/gen.py --check`.
- [ ] Pin only the required third-party SDK/RTOS files in `vendor/MANIFEST`,
      verify against upstream tags/commits (`python tools/vendor.py --check`
      and `verify-upstream`), and never patch vendored files.
- [ ] Add `firmware/targets/<target>/notices/notices.json` listing only the
      components actually linked into the target images, generate
      `THIRD_PARTY_NOTICES.txt` via `host/gui/notices/gen_notices.py`, and
      register the notice pair in `tools/dev.py` (`NOTICES`) and
      `tools/validation/plans.py` (`plan_gen`).

## 2. Shared platform code & pure tests

- [ ] Put pure C++20 boot/protocol helpers under `firmware/platforms/<platform>/boot/`
      and wire them into `firmware/test/native/CMakeLists.txt` with unit tests
      covering the loader-app handoff, vector-table validation, fault codes,
      and checked `constexpr` clock/flash wait-state derivation.
- [ ] Keep target-independent silicon/CPU code (e.g. MPU, caches, ECC flush,
      fault trampolines, bootloader jump) under `firmware/platforms/<platform>/`
      without duplicating logic across targets.
- [ ] Give every new folder of `firmware/platforms/<platform>/` and the target a row
      in [`tools/layers.yaml`](../tools/layers.yaml)
      ([layers](../firmware/README.md#layers)): `layer: 6` for a driver, `backend_of`
      for the backend of a shared component, `layer: 7` with `kind: target` for the
      target. Name the target as a provider of each supplied header that it writes, such
      as `diag_platform_config.hpp`, and add the SDK's headers to `outside_headers`.
      `python tools/layers.py` lists what is missing. A platform never includes another's
      code; what two of them share goes into a component.
- [ ] Implement [`pin_drive::set()`](../firmware/components/pin_drive/README.md) for the
      drive levels of the MCU's table.

## 3. Target layout, clocks & startup (`firmware/targets/<target>/`)

- [ ] Define flash partitions, RAM regions, main stack sizes, and retained
      handoff offsets once in `memory_map.json`; generate the linker memory
      fragment and C++ header from CMake and read the same JSON from flashing
      and packaging tools.
- [ ] Put the main stack where overflow traps safely (or add an MPU guard) and
      place the FreeRTOS heap explicitly in bulk DMA-capable RAM if DTCM is
      reserved for CPU-only data.
- [ ] Isolate vendored C sources in their own CMake targets without the shared
      warnings, mark vendor include directories as `SYSTEM`, and call
      [`drivelink_warnings()`](development.md#compiler-warnings-cmakedrivelinkwarningscmake)
      on every first-party target. The build output has no warning. The call also limits
      each stack frame to 1,024 bytes; check once that the new compiler refuses a larger one.
- [ ] Mark every function that returns `core_os::Err`, and every result type that
      reports a failure, `[[nodiscard]]`.
- [ ] Add `firmware/targets/<target>/README.md` documenting the flash/RAM
      partition, MPU attributes, clock tree, status/fault blink codes, and local
      build and flash commands.

## 4. Validation, CI & bench tooling

- [ ] Add the cross-toolchain setup to `tools/setup_linux.sh` and
      `tools/setup_windows.py` (`tools/validation/toolchains.py`).
- [ ] Add the build check in `tools/validation/checks.py`, `plans.py`,
      `ci_affected.py`, `ci_images.py` (when a new container profile is needed),
      and `.github/workflows/ci.yml` with a unit test covering check inputs.
- [ ] Add the target's build to the `firmware` area of `AREAS` in `tools/tidy.py`, so that
      [clang-tidy](development.md#clang-tidy-toolstidypy) analyses the files that only this target
      compiles, and what that build reads to the check's inputs.
- [ ] Give each image a row in `IMAGES` of `tools/size_trend.py` and its build folder a
      place in `.github/workflows/size-trend.yml`
      ([size and stack trend](development.md#size-and-stack-trend-toolssize_trendpy)). Its
      link must write a map.
- [ ] Add a subcommand to `tools/bench_fw.py` reading `memory_map.json` with a
      per-board lock file (separate from other boards' locks), plus unit tests
      in `tools/tests/test_bench_fw.py`.
- [ ] Document the bare-board procedure in [docs/bench.md](bench.md) and its
      deferred checks with their pass criteria in
      [plans/hardware-checks](../plans/hardware-checks/README.md). Add the board to
      `BOARDS` in `tools/hwchecks.py`.
- [ ] List the target's module types in the
      [target manifest](../tools/handbook/target_types.yaml) and run
      `python tools/handbook/reference.py`.
