# Servo module (`mod_servo`)

`actuator.servo_pwm` (`type_id: 0x23`): a standalone positional RC PWM servo,
commanded directly by position.

| Type | Generated reference | Definition | Registered by |
|---|---|---|---|
| `actuator.servo_pwm` | [actuator.servo_pwm.md](../../../docs/protocol/types/actuator.servo_pwm.md) | [YAML](../../../protocol/defs/actuator.servo_pwm.yaml) | `kServoPwmType`: both main controllers and vdev |

Diagnostic codes, stages and arguments are in
[diag codes](../../../docs/protocol/diag-codes.md).

## Source map

| File | Responsibility |
|---|---|
| [`servo_pwm.cpp`](src/servo_pwm.cpp) | The pure module logic |
| [`hardware.hpp`](include/mod_servo/hardware.hpp) | The hardware seam `ServoOutput`: `writeDuty`, `stop`, `resolutionBits`, `setFallback`, `poll` |
| [`shared_logic.hpp`](include/mod_servo/shared_logic.hpp) | The logic as a class over a traits struct |

Backends of the seam:

| Build | Backend | Resolution | Timer |
|---|---|---|---|
| ESP32-S3 | [`servo_hw_idf.cpp`](../../platforms/esp_idf/module_adapters_idf/src/servo_hw_idf.cpp) over [`servo_hal::Servo`](../../platforms/esp_idf/servo_hal/README.md) | 14-bit LEDC, no contention with MCPWM motors | `unit` names the channel, 0..7, and `ledc_timer` its timer, 0..3, which servos at one frequency share |
| STM32H723 | [`module_adapters`](../../platforms/stm32/module_adapters/README.md) over the TIM driver | 16-bit ticks, scaled to the timer period | `unit` names the timer (TIMn); `ledc_timer` must be none |
| An aux controller's channels | [mod_aux_link](../mod_aux_link/README.md) | The aux's | The aux's |
| vdev | [`servo_hw_sim.cpp`](../../../host/vdev/src/servo_hw_sim.cpp) | | |
| Native tests | [`fake_servo_hw.cpp`](../../test/native/tests/fake_servo_hw.cpp) | | |

The core refuses an unset unit or timer and a timer named at two frequencies
(multi_controller/D-87, multi_controller/D-70).

## Module contract

- **Startup.** `start()` binds all parameters, signals and inputs first,
  validates `pwm_pin` and `unit`, and claims the hardware last. Each backend
  opens through
  [`core_os::openOrNull()`](../core_os/include/core_os/hardware_open.hpp), so
  a failed setup returns its error and leaves no device.
- **Destruction** forces the output low, releases the hardware and clears
  latched diagnostics.
- **Loop placement** is `realtime: any` (either kind of loop). `tick()`,
  `onArmTransition()`, `emergencyStop()` and `runAction()` never allocate,
  block or log.
- **Emergency list.** Because the module is in the `actuator.*` category,
  `Core` puts every instance on its emergency list (the generated
  `emergency_stop` flag, implicit for actuators), so safety stops (`DISARM`,
  watchdog timeout, loop stall, `Core::stop()`) invoke `emergencyStop()`.
- **Not a motor actuator.** It intentionally does **not** expose
  `mod_motor::kActuatorInterface`, so wiring a `controller.cascade_pid` to a
  servo fails cleanly at startup.
- **`poll()`.** The logic calls it once per tick from the owning loop, before
  the tick's output, for a backend with loop-side work of its own (the aux
  backend's `ConfigRejected`). Locally it is a no-op.
- **Settings.** Only `trim` and `max_speed` are live while armed. `pwm_pin`
  and `pwm_freq_hz` are `reboot_required`. All calibration, limit, `invert`,
  `disarm_mode`, `park_position` and `pwm_pin.drive` params are
  `locked_while_armed`. There is no Kconfig.
- **Drive.** `pwm_pin.drive` sets how hard the pin switches
  ([pin_drive](../pin_drive/README.md)). A change that fails is a `DriverFault` until one
  succeeds. On an aux controller, a changed drive of any of its pins stops the pulses
  until the link is back, also in `hold_park`: a load the servo holds can move
  ([Drive levels](../mod_aux_link/README.md#drive-levels)).

### Shared logic

The logic is one compiled class: `createServoPwm(traits)`.

- A `ServoTraits` names the items the logic binds, its runtime diag codes
  (`DriverFault`, `ConfigInvalid`) and an `open` function that binds the
  type's own hardware params (the GPIO pin here) and opens its backend.
  `apply_drives` applies a changed [drive setting](../pin_drive/README.md).
- `kServoPwmTraits` is the local type's. The aux servo type
  (`actuator.aux_servo_pwm`, [mod_aux_link](../mod_aux_link/README.md)) is a
  second instantiation; `ServoHw` holds its `node` ref.
- Its `InitFailed` comes from the type's own diag source.

### Fallback pulse

`ServoOutput::setFallback(ticks)` tells a backend with its own watchdog (an
aux servo) what to output when that watchdog trips: the park pulse while
`hold_park` holds with a valid config and no `DriverFault`, otherwise 0 (stop
pulses).

- The logic calls it from the owning loop only (after `start()`, each tick,
  arm transition and action) and only when the value changed, so it follows
  `trim`, `park_position`, the config and faults. A fault the monitor raises
  reaches it at the loop's next tick, before the next frame.
- A backend starts with a fallback of 0 (the logic never sends a first 0) and
  keeps the value in an atomic, since the servo's loop need not be the one
  that sends its frames.
- Locally it is a no-op.

## Calibration, soft limits and motion shaping

Angles are in `rad`, speeds in `rad/s`, frequency in `Hz` and pulse widths in
microseconds (`us`).

1. **Cross-parameter validation (`ConfigInvalid`)**, checked in `start()` and
   on any config-parameter change:
   - `min_pulse_us < max_pulse_us`
   - `max_pulse_us * pwm_freq_hz < 1_000_000` (leaves positive low margin
     below 100% duty)
   - `min_angle < max_angle`
   - `min_angle <= limit_min <= limit_max <= max_angle`
   - `park_position` is finite

   When invalid, `actuator_servo_pwm.ConfigInvalid` (`blocks_arm: true`) is
   raised and PWM is forced low even in `hold_park`. It clears automatically
   once parameters become valid.
2. **Soft limits and non-finite inputs.** Incoming `position_sp` and
   `park_position` are clamped to `[limit_min, limit_max]`. Non-finite
   `position_sp` values are ignored without disturbing the active output.
3. **Slew-rate limiting (`max_speed`).**
   - `max_speed == 0` passes `target_position` straight through to
     `applied_position`.
   - `max_speed > 0` steps `applied_position` toward `target_position` by at
     most `max_speed * dt_s` per tick.
   - When energizing from an unpowered state (`output_active == false`), the
     first tick snaps directly to `target_position`. When already energized
     (such as transitioning out of `hold_park`), motion slews smoothly from
     the current `applied_position`.
4. **Angle-to-pulse mapping.**
   - `u = clamp((applied_position + trim - min_angle) / (max_angle - min_angle), 0, 1)`
     (so `trim` never overdrives `[min_pulse_us, max_pulse_us]`).
   - If `invert` is `true`, `u = 1 - u`.
   - `pulse_us = min_pulse_us + u * (max_pulse_us - min_pulse_us)`.
   - Rounded to the backend's duty ticks and clamped strictly below 100% duty
     (`[1, 16382]` at 14 bits).

## Safety, `disarm_mode` and `waiting_for_command`

- **`disarm_mode = stop_pwm` (default).** The output is forced low from
  hardware creation, while disarmed, and on every `emergencyStop()`. Signals
  report `output_active = false`, `applied_pulse_us = 0.0`,
  `applied_position = 0.0`, `target_position = 0.0` (all wire `f32` signals
  stay finite; `output_active` indicates whether pulses are driven).
- **`disarm_mode = hold_park`.** While disarmed (with valid config and no
  `DriverFault`) and on normal `emergencyStop()`, the output holds the
  precomputed `park_position` pulse. On `DriverFault`, `ConfigInvalid` or
  instance destruction, PWM is always forced low regardless of `disarm_mode`.
- **`onArmTransition(true)`** clears stale pre-ARM receipts and sets
  `waiting_for_command = true`, keeping the current disarmed output
  (`stop_pwm` stays low; `hold_park` keeps holding `park_position`) until a
  fresh `position_sp` command (group or `testgen`) or the `park` action
  arrives.
- **Stop-epoch concurrency.** `emergencyStop()` may run on the monitor task
  concurrently with `tick()`, `onArmTransition()` and `runAction()` on the
  owning loop. Every stop increments atomic `m_stop_epoch` and sets
  `m_stopped = true` before writing hardware; active writes and ARM releases
  re-check `m_stop_epoch` afterward and re-apply emergency output if a monitor
  stop raced them.

## Actions (`runs_in: loop`)

Both actions are refused with `Result::NotArmed` (`Detail::WrongState`) while
disarmed:

- **`release`** stops PWM pulses (`output_active = false`) and re-enters
  `waiting_for_command = true` until a fresh `position_sp` command or `park`
  arrives.
- **`park`** clears `waiting_for_command` and targets clamped `park_position`
  (slewing if energized with `max_speed > 0`, or snapping if unpowered).

## Diagnostics (`actuator_servo_pwm`)

| Code | Name | Behavior |
|---|---|---|
| `1` | `InitFailed` | Start failed. `arg0 = 1`: `pwm_pin` or `unit` unset. `arg0 = 2`: the hardware refused, e.g. `ESP_ERR_INVALID_STATE` on the S3 when the channel is taken or the timer runs at another frequency. |
| `2` | `DriverFault` | Latched (`disarms: true`). Raised if any hardware write or stop fails; forces output low. |
| `3` | `ConfigInvalid` | Latched (`blocks_arm: true`). Raised on cross-parameter violation; forces output low and blocks ARM until corrected. |

`DriverFault` clears on the next tick whose hardware call and last emergency
stop both succeeded (still requires `ACK_FAULT`). Disarmed in `hold_park` with
a valid config, that call is the park write: the fault stays raised, the
output stopped, while the write keeps failing (it doesn't clear on a stop that
succeeds).

## Rules

- The [local backend setup](../core/include/core/local_hardware.hpp) handles
  unset pin or unit values and backend failure. Servo configuration, actions
  and output remain in `src/servo_pwm.cpp`.
- Keep `src/servo_pwm.cpp` pure (no IDF/FreeRTOS headers, no `esp_err_t`).

Native tests: `test_servo_module.cpp`, on the fake backend under the real-time
guard.
