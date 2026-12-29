# Motor modules

The motor module types and the pure motor interfaces
([`interfaces.hpp`](include/mod_motor/interfaces.hpp)): the cascade PID
controller, the PWM+DIR actuator and the quadrature feedback.

| Type | Generated reference | Definition | Registered by |
|---|---|---|---|
| `controller.cascade_pid` | [controller.cascade_pid.md](../../../docs/protocol/types/controller.cascade_pid.md) | [YAML](../../../protocol/defs/controller.cascade_pid.yaml) | `kTypes`: both main controllers and vdev |
| `actuator.pwm_dir` | [actuator.pwm_dir.md](../../../docs/protocol/types/actuator.pwm_dir.md) | [YAML](../../../protocol/defs/actuator.pwm_dir.yaml) | `kHardwareTypes`: both main controllers and vdev |
| `feedback.quadrature` | [feedback.quadrature.md](../../../docs/protocol/types/feedback.quadrature.md) | [YAML](../../../protocol/defs/feedback.quadrature.yaml) | `kHardwareTypes`: both main controllers and vdev |

- `feedback.quadrature` uses the
  [velocity estimator](../velocity_estimator/README.md) and
  `controller.cascade_pid` the [cascade](../cascade/README.md) library.
- Runtime settings come from the type YAML. On the ESP32-S3, the MCPWM timer
  resolution and PCNT limits are Kconfig in
  [motor_hal](../../platforms/esp_idf/motor_hal/README.md) and
  [rotary_encoder_hal](../../platforms/esp_idf/rotary_encoder_hal/README.md).
- Diagnostic codes, stages and arguments are in
  [diag codes](../../../docs/protocol/diag-codes.md).

## Source map

| File | Responsibility |
|---|---|
| [`controller.cpp`](src/controller.cpp), [`pid_binding.hpp`](include/mod_motor/pid_binding.hpp) | `controller.cascade_pid` in core bindings; the gain and telemetry binder both cascade controllers use |
| [`pwm_dir.cpp`](src/pwm_dir.cpp), [`quadrature.cpp`](src/quadrature.cpp) | The pure logic of the hardware types |
| [`hardware.hpp`](include/mod_motor/hardware.hpp) | The hardware seam: `PwmDirOutput`, `QuadratureCounter` |
| [`shared_logic.hpp`](include/mod_motor/shared_logic.hpp) | The logic as a class over a traits struct |

Backends of the seam:

| Build | Backend |
|---|---|
| ESP32-S3 | [`motor_hw_idf.cpp`](../../platforms/esp_idf/module_adapters_idf/src/motor_hw_idf.cpp) over `motor_hal::Motor` and `rotary_encoder_hal::Encoder` |
| STM32H723 | [`module_adapters`](../../platforms/stm32/module_adapters/README.md) over the STM32 TIM driver |
| An aux controller's channels | [mod_aux_link](../mod_aux_link/README.md) |
| vdev | [`motor_hw_sim.cpp`](../../../host/vdev/src/motor_hw_sim.cpp): the S3's by models, the H723's by its own `module_adapters` over a simulated TIM driver |
| Native tests | [`fake_motor_hw.cpp`](../../test/native/tests/fake_motor_hw.cpp) |

## Wiring and ownership

Wire a controller's required `actuator` and `feedback` refs in the same
real-time loop. Creation is dependencies first; ticks run feedback,
controller, actuator.

- **Interfaces.** `Instance::queryInterface` resolves `kActuatorInterface` and
  `kFeedbackInterface` once at startup, without RTTI; unknown interfaces
  return null. The core stays independent of motor-specific interfaces.
- **The claim.** An actuator exposes one loop-owned `ControlPort`. The
  controller claims it at startup and a second claim fails. A failed
  controller releases its claim.
- **Lifetime.** A shared lifetime keeps release safe regardless of layout
  record destruction order. Allocate or copy shared ownership only at startup
  and destruction; ticks access plain fields.
- **Controller startup failures** use `core.InstanceStartFailed` with a stage
  for missing or incompatible refs or an occupied actuator, and the
  failed-instance ARM interlock applies.
- **Emergency force.** The actuator gates the port's duty with its
  independent emergency force, which the controller cannot clear. Actuators
  must keep the core's `onArmTransition`/`emergencyStop` concurrency
  contract.
- **Simulation.** A simulated actuator may also expose `plantObservation`.
  Hardware actuators return false and get physical feedback from a separate
  feedback module.

## Hardware types

The module logic is pure and reaches hardware only through the seam:
`PwmDirOutput` (`write`, `forceLow`, `releaseForce`, `poll`) and
`QuadratureCounter` (`read`, `timing`, `poll`), opened at `start()`.

- `start()` binds everything first and takes the hardware last: an instance
  that failed after taking it would hold an output no monitor list stops.
- A backend hands out its device through
  [`core_os::openOrNull()`](../core_os/include/core_os/hardware_open.hpp): its
  setup returns the error, and a device whose setup failed is destroyed
  before `start()` sees it.
- The logic calls `poll()` once per tick from the loop, before the tick's
  write or read, for a backend with loop-side work of its own (the aux
  backends raise `ConfigRejected` there). Locally it is a no-op.
- A counter whose longest input filter is shorter than `glitch_ns` says so
  through `glitchCapped()`. The type then reports `EncoderGlitchCapped` once
  and starts (multi_controller/D-156).

### Counter timing

A read returns a `QuadratureSample`: the count, its sample time and whether
it is new.

| `timing()` | Counter | dt for the estimator |
|---|---|---|
| `Nominal` | The local ones: they sample at the read, and every sample is new | The tick's nominal dt (period × elapsed ticks) |
| `Measured` | The aux backend: its samples carry their own times | The time between fresh samples |

- **Stale sample:** either timing keeps the measurement unchanged. With
  nominal timing the stale tick's dt joins the next interval.
- **Measured sample not after the previous one** (a reset or reordered time
  base): updates the count and position, keeps the velocity and becomes the
  base of the next interval (`VelocityEstimator::rebase`).
- **Sample with `restart`** (the counter restarted, as after an aux reset;
  the backend continued its count): updates the count and position, becomes
  the new base, and the velocity starts again from 0.

### Shared logic

The logic of both types is one compiled class each: `createPwmDir(traits)`
and `createQuadrature(traits)`.

- A traits struct names the items the logic binds, its runtime diag codes
  (`DriverFault`, `ReadFailed`) and an `open` function that binds the type's
  own hardware params (GPIO pins here; aux pins and the node ref for the aux
  types) and opens its backend. The PWM+DIR one also has `apply_drives`, which
  applies a changed [drive setting](../pin_drive/README.md): to the pins here, to
  the node for the aux type.
- `kPwmDirTraits` and `kQuadratureTraits` are the local types'. The aux types
  (`actuator.aux_pwm_dir`, `feedback.aux_quadrature`;
  [mod_aux_link](../mod_aux_link/README.md)) are second instantiations with
  their own traits. `PwmDirHw` and `QuadratureHw` hold the `node` ref for
  them.
- A type's `InitFailed` comes from its own diag source, which the core
  resolves from the type.

### actuator.pwm_dir

It has no duty input of its own; only a claimed controller port drives it.
`duty_limit` is a hard cap after the controller. `applied_duty` is reported
after the gate and cap, before `invert`. `invert` is locked while armed.

**Unit and frequency.** `unit` names the hardware
(multi_controller/D-87); the core refuses an unset or shared one.

- **ESP32-S3:** the MCPWM unit, 0..5. Each instance has an operator and a
  timer of its own. An operator's two generators share one force register
  that the driver updates read-modify-write, so outputs forced and released
  from different tasks must not share it.
- **STM32H723** (multi_controller/D-67): the timer (TIMn); the PWM pin's
  channel on it comes from the MCU's pin table.
  - Outputs on one timer share it at one `pwm_freq_hz`: the SET checker
    refuses another frequency (`FrequencyConflict`) or a taken channel.
  - Each output's force is its own channel's OCxM, changed with interrupts
    masked, so it never undoes another output's force.
  - TIM5 is the system clock and is refused.
- `pwm_freq_hz` is 5 to 100 kHz, default 25 kHz, applied at the next boot. On
  the S3 a higher frequency leaves fewer duty steps; see
  [motor_hal](../../platforms/esp_idf/motor_hal/README.md#kconfig).

**Drive.** `pwm_pin.drive` and `dir_pin.drive` set how hard the pins switch
([pin_drive](../pin_drive/README.md)). The level is applied while the output is still forced
low, and live while disarmed. A live change that fails is a `DriverFault` until one succeeds.

**Force and gate.**

- The output is **forced low from creation**, before the PWM actions are set,
  until `onArmTransition(true)`. That transition writes zero duty, releases
  the force and only then opens the atomic gate.
- DISARM and `emergencyStop()` force the hardware and close the gate.
- Every stop first bumps an atomic stop epoch. The ARM release reads the epoch
  before and after and stops again if a monitor stop raced it, so a stale
  release never undoes a monitor stop. The monitor's force also repeats while
  disarmed.
- Only the PWM pin is forced; DIR is left as it is.

**Direction.** DIR is high for negative duty (before `invert`) and is written
only with a nonzero compare value (`Motor::write`); a zero write leaves it.

- **A reversal passes through one zero tick.** A nonzero duty is written only
  when the previous request had the same sign or was zero. The compare value
  applies at the next PWM period but DIR at once, so DIR never flips under a
  live compare value of the other sign.
- That needs the zero write and the next one to be more than a PWM period
  apart. The `pwm_freq_hz` range guarantees a PWM period (at most 200 µs)
  below the shortest loop period (500 µs at 2 kHz), and a native test ties
  the two ranges together.
- A tick that starts late can still come closer than that to the next one: at
  both limits, if it is over 300 µs late, or 960 µs late with the default
  25 kHz at 1 kHz.
- A request that alternates sign every tick writes zero rather than a
  one-sided bias.

### feedback.quadrature

- `unit` names the counter (multi_controller/D-87): the PCNT unit on the
  ESP32-S3 (0..3), the timer on the STM32H723.
- `glitch_ns` (0 to 10000, default 1000, 0 turns it off; applied at the next
  boot) sets its glitch filter. `pullup` selects the internal pull-ups.
- Signal IDs match `feedback.mock`.
- The module never resets the count; arm transitions re-prime only the
  velocity estimator.
- Changing `invert`, which is locked while armed, flips the count's sign and
  re-primes the estimator.

### Failures

- **Start:** each hardware type reports its own `InitFailed` in place of
  `core.InstanceStartFailed`, with a stage for an unset pin or unit or a
  driver failure (on the S3 `ESP_ERR_INVALID_STATE` when the named unit is
  taken). The failed-instance ARM interlock applies.
- **Tick:** `actuator_pwm_dir.DriverFault` and
  `feedback_quadrature.ReadFailed` are latched codes flagged `disarms`, raised
  on the first faulty tick or by the monitor when its force fails.
- **DriverFault:** a failed write or release forces the output. It clears on
  the next tick whose write succeeds and whose last force succeeded,
  whichever side raised it; a failed release therefore clears at once, so ARM
  can be retried after ACK_FAULT.
- **ReadFailed:** a failed read keeps the count and reports NaN position and
  velocity, so the controller outputs zero duty that tick. It clears on the
  next good read.

## Controller

The control logic is the [cascade](../cascade/README.md) library;
[`controller.cpp`](src/controller.cpp) binds its params, signals and inputs,
owns the refs and the actuator claim, and passes `fresh` from the input
receipts against the boundary of the last mode change or arm transition. The
[PID binder](include/mod_motor/pid_binding.hpp) binds gains and telemetry in
descriptor order for both controllers; each supplies its own storage,
including the local integrator alias and the aux telemetry values.

- `open_loop`: bounded `duty_sp` to duty.
- `velocity`: bounded `velocity_sp` through the velocity PID to duty.
- `position`: position PID through `velocity_limit`, then velocity PID through
  `duty_limit`. Position feeds velocity, velocity feeds duty.
- `vel.*` and `pos.*` gains and derivative cutoffs are live persisted
  parameters. The duty interval is symmetric and includes zero.
- Signals expose feedback, commanded duty, the internal velocity target, the
  waiting state and both PIDs' error, P, I, D and integrator values. The I
  term and integrator are the same output-domain state. `reset_integrators`
  resets both PID histories.

The observable mode-change and `waiting_for_command` rules are in
[Motor controller commands](../../../docs/protocol/core.md#motor-controller-commands).
Implementation details:

- **Mode change.** It applies through the loop param batch. On a change while
  armed, the controller captures current feedback, holds the previous duty
  for that tick within current limits, and presets both integrators without
  derivative kick.
- **Waiting.** Until a fresh active-input command arrives it holds measured
  velocity, measured position or previous duty as the mode requires. The
  setpoint is captured once, not continually followed. P-only tuning can
  retain a transfer bias after an integrator preset; nonzero integral gain
  removes steady-state error.
- **Release.** Inactive or unrelated inputs and rejected frames never release
  `waiting_for_command`. Receipt metadata is internal to the owning loop and
  is not on the wire.
- **Arm transitions.** ARM and DISARM clear histories and receipts and
  initialize duty and velocity to zero and position to the current
  measurement. They never clear encoder position or source storage, and
  disarmed mode changes cannot restore old duty on ARM.
- **Precedence.** The actuator force always takes precedence; the duty signal
  is a controller command, not proof of physical effort.

The [PID kernel](../pid/README.md) is allocation-free and nonlogging, with
derivative on measurement and conditional integration at saturation. Encoder
count differencing handles int32 wrap.

## Validation

All native tests run under the real-time guard.

- `test_motor_modules.cpp`: control, the field each PID gain and telemetry
  signal is bound to, six directed mode changes, receipts, ownership, delays,
  emergency force, count wrap and repeatable noise.
- `test_motor_hardware.cpp`: the hardware types on the fake backend.
  - Output: forced from creation, the arm gate, cap, invert, the reversal
    tick and sign alternation, a monitor stop inside the ARM release, monitor
    stops concurrent with ticks.
  - Failures: DriverFault and ReadFailed, start stages, destruction.
  - Settings and control: the PWM frequency and glitch filter from settings to
    driver; count scaling, invert and wrap; velocity and position control on a
    fake plant.
  - A second, test-only instantiation of each type with its own traits: a
    counter with measured timing, stale samples and sample times that don't
    advance; a nominal counter's stale ticks.
- Host integration: `host/test/motor_smoke.py` runs through the CLI on vdev.
  For bare-board runs, real-module pins and first-run safety, see the
  [motor controller smoke](../../../host/README.md#motor-controller-smoke)
  and the [bench instructions](../../../docs/bench.md#pins-for-real-modules).
