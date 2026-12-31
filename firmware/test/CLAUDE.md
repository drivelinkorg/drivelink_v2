# Test rules

These add to [firmware rules](../CLAUDE.md). Paths below are repo-relative.
Commands/toolchains, check selection, logs and CI behavior are in
[docs/development.md](../../docs/development.md).

## Native tests

- Register new native-build sources alongside the related implementation in
  `firmware/test/native/CMakeLists.txt`. Protocol tests live in
  `protocol/test/`. Core must not depend on shim headers. For non-core
  sources needing a new `CONFIG_*`, update the native shim defaults.
- Keep native KV storage in-memory by default. Model reboot with a new Core
  on the same store. Use an isolated file store when testing file persistence.
  Reuse generator fixture types.
- Use the shared set-up in `firmware/test/native/tests/` and extend it rather
  than copy it: `module_test_support.hpp` (manual scheduling, layouts, boot,
  command groups, SETs, reports, the `CoreRig` base of a module fixture),
  `core_test_modules.hpp` (fixture modules and layouts for the core tests),
  `aux_link_rig.hpp` and `aux_module_manual.hpp` (aux link),
  `core_link_rig.hpp` and `diag_reporter_rig.hpp` (the host's side of a native link), and
  `stm32_h7_model/` and `stm32_f4_model/` (STM32 registers with the manuals'
  rules, see [their README](native/tests/stm32_model/README.md)). A rule that a
  driver breaks isn't loosened or left out: it stays off with its reason
  (simulation/D-73).
  The aux link's test master and fakes are in `aux_controller/test/support/`.
  The steps and CHECKs of a case stay in the case.
- Never assert a real-time latency or a fixed-time outcome: a loaded desktop
  wakes a 1 ms sleep 100 ms late or more. Wait for the condition (tick until
  it holds), bounding the wait only as a hang guard (about 10 s); wait for
  another thread's progress rather than assume it ran; bound counts by the
  time measured, not the time slept.
- Preallocate real-time fixture observations. The native guard fails unexpected
  allocation/blocking; suppress its sink only for deliberate violation tests.
  Capture concurrency tests sample directly: a scheduler-delayed whole `runTick`
  can count an overrun and allocate through the native diagnostic sink.
- Test helpers may boundedly retry `Withdrawn` (`module_test::retryWithdrawn()`) and
  group-only `StagingBusy`, which guarantee no effect. Never extend this to an ARM refused with
  Busy/`DisarmRaced`, which a real DISARM cancelled (ci_gate/D-32), nor to
  timeout, opaque action Busy or expected-refusal cases; production mutation
  retry policy stays unchanged.
- Sparse diagnostic slots can run out across the test binary. Check a latched
  code through `diag_active.hpp`: `safetyActive()` for one that blocks ARM or
  disarms (without a slot it reads the safety overflow), `activeIs()` for any
  other (without a slot it skips the check).

## Hardware tests

- `pytest_uart_comm.py` requires the separate HIL app; smoke scripts require
  main firmware. Ports and serial traps are in `docs/bench.md`; `tools/hil.py
  status --all` shows the board state. Keep
  `firmware/test/uart_comm/protocol.py` in sync with framing changes.
- Restore layouts/settings after smoke checks. Bench tests require normal
  restoration (`docs/bench.md`).
- Use real IDF images for physical OTA tests, never native fixtures.
- Deferred checks and their pass criteria are files in `plans/hardware-checks/`;
  results go to `plans/hardware-log.md`.

## Validation

- Verify that a check run by CI discovers and executes each new suite. When a
  suite needs a separate check, register it in `tools/validate.py`'s `CHECKS`
  and invoke it from the CI job with the required toolchain. Run checks sequentially.
- Report skipped/unavailable checks. Use `--force` after a toolchain change:
  fingerprints track sources, not tools.
  [The validation guide](../../docs/development.md#validation-toolsvalidatepy)
  covers logs, warning scans and the single compiler-crash retry.
