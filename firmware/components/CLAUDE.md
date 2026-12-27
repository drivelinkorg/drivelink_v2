# Component rules

These add to [firmware rules](../CLAUDE.md). Read the affected component's README
before changes; core subsystem contracts are in
[core/README.md](core/README.md) and [core_os/README.md](core_os/README.md).
New modules follow [the checklist](../../docs/adding-a-module.md).

## Boundaries

- Public headers go in `include/`, internal headers in `priv_include/`, code in
  `src/`; public headers must not include private ones. Explicitly list sources
  and IDF dependencies in CMake; public dependencies use `REQUIRES`.
- A component uses lower [layers](../README.md#layers) only. The `layers` check
  (`python tools/layers.py`) enforces it, with the platform-free headers and the
  banned calls; a new folder or same-layer dependency changes `tools/layers.yaml`.
  Never fix a link error with a dependency upwards.
- `core_os` backends live in `backend/freertos/`, `backend/native/` and the
  platforms' `core_os/` folders ([ESP-IDF](../platforms/esp_idf/README.md#core_os),
  [STM32](../platforms/stm32/core_os/README.md)). Select sources and include
  dirs in CMake. Keep native-only filesystem helpers in the native backend.
- Core and pure module logic must build natively and may reuse platform-independent
  components. Keep hardware access, IDF/RTOS headers, `sdkconfig.h`, `CONFIG_*`
  and `esp_err_t` in the platform layer. Pass Kconfig settings to core through
  `CoreConfig` and use `core_os::Err` for cross-platform errors.
- Mark every function that returns `Err` or `esp_err_t` `[[nodiscard]]`; `tools` checks the headers.
- Pure core reports through the `core_os` diagnostic sink, which `diag` implements;
  `core_os` never depends on `diag`. HALs, `rtos_util`
  and `pid` return errors without depending on `diag`; their caller reports.
- A setting a user changes on a deployed device (limits, timing, per-module
  values) is a system or module param: the YAML owns its default and range, and
  nothing duplicates it in Kconfig. Kconfig holds what the build decides: the
  UART port and payload, task stacks and priorities, queues, buffers and
  build features, with valid ranges. Wire/math constants stay `constexpr`.
- A setting that sizes memory is `reboot_required` and joins the core's RAM
  estimate.
- Third-party source stays untouched in `vendor/`; wrap it.

## Ownership and diagnostics

- Hardware owners are noncopyable; allow moves only when safe. Expose readiness
  and the initialization error when construction can fail. Stop/reset are
  explicit and idempotent. Caller synchronizes writes unless documented otherwise.
- Enforce hardware limits and prevent conflicting claims on scarce peripherals.
  Release acquired resources in reverse order, including after partial failures.
- Instance actions go through `Core::runAction`; paused actions require an
  acknowledged pause. Their fixed buffers must not escape the call.
- Diagnostic instance identity is the explicit instance argument, never a
  repurposed code arg. Keep actionable stage/cause/ID information in numeric
  args (there is no console text); use named, documented numbers and never renumber.
  Module diag code 1 is `InitFailed`, reported instead of generic start failure.
- Resolve/claim interfaces before loops start; never copy shared ownership in a
  tick. Bind before acquiring hardware.
- One output's force or release must never undo another's
  (multi_controller/D-67): on the S3 a forced actuator owns its MCPWM operator
  and never shares its read-modify-write force register; on STM32 outputs may
  share a timer, and each force is its own channel's OCxM, changed with
  interrupts masked.

## Subsystem contracts

- Core README holds groups, sources, capture, testgen and paused-update contracts.
  Preserve owning-loop state and preallocated single-attempt claims; never
  spin/wait in loop/RX paths or read another loop's plain bindings.
- [mod_motor/README.md](mod_motor/README.md) holds interface lifetime, command
  freshness and emergency force. Keepalives never freshen stale setpoints.
- [mod_imu_i2c/README.md](mod_imu_i2c/README.md) holds shared I2C,
  non-real-time placement and atomic paused calibration updates.
- [time.md](../../docs/protocol/time.md) and [ota.md](../../docs/protocol/ota.md)
  hold timestamp ownership and boot-selection/confirmation contracts.
