# M10a — STM32 TIM driver and pin types on the H723 (bare)

Approved on 2026-12-16. M10a gives the H723 its first types that drive
pins: `actuator.pwm_dir`, `feedback.quadrature` and `actuator.servo_pwm`,
on a shared STM32 TIM driver in `firmware/platforms/stm32/tim/` that the
F411 aux can reuse (D-6). Timers are shared at one frequency, and the force
is an interrupt-masked read-modify-write (D-67). M10a also qualifies the
H723 for the standing pin approval (D-55, D-74).

M10 is split (D-155). M10a checks the outputs natively, on a register shim,
and on the bench on declared unconnected pins through the device's own
signals. [M10b](roadmap.md#m10--stm32-tim-drivers-and-types-on-the-h723)
measures them on the RP2350 fixture: Fixture Protocol v4 with H723 capture
and quadrature lines, the H723 harness, and M8's deferred fixture-timed
checks. The roadmap's in-firmware measurement is dropped.

Base: `origin/main` at `4349115`. Estimated size is about 2,800 changed
lines. Difficulty 7/10, importance 9/10.

## Decisions

D-155 to D-159 in [decisions.md](decisions.md): the split, the glitch
filter cap with a warning diag, the 16-bit encoder count extension, the
advanced timers with MOE set at start, and the H723 bare roles in the
inventory.

## Facts checked

- ST CMSIS `stm32h723xx.h` (in `vendor/`): the encoder interface is on
  TIM1/2/3/4/5/8/23/24; TIM2/5/23/24 count in 32 bits; CCPC and the COM
  event exist only on TIM1/8/15/16/17, so OCxM can't be preloaded on the
  other timers; break and MOE are on TIM1/8/15/16/17.
- AN4013 Rev 15, Table 4 (the H72x/73x timer set) and Table 7 (MOE = 0
  disables or idles every output of an advanced timer).
- `target_config.hpp`: the APB1 timer clock is 240 MHz. APB2 computes to
  240 MHz as well; step 3 asserts it.
- `hwcaps`: TIM23 and TIM24 have no pins on the VGT6 package, TIM5 is
  reserved, CHxN pins are skipped, the encoder functions sit on CH1 and CH2
  of encoder timers only, and the checker reports `UnitBusy`,
  `ChannelConflict` and `FrequencyConflict`.
- Read in RM0468 in step 1: OCxM isn't preloaded without CCPC, the reset
  value of CCPC, the ICxF table, the encoder SMS modes and `TIMx_CR1.CKD`.

## Steps

1. **Plan record and status.** This file; the roadmap's M10 split into M10a
   and M10b; D-155 to D-159 and the design wording; status rows (M9c, M9
   and M13 merged, M10a in progress, M10b planned); draft PR. Read the
   RM0468 facts above.
2. **`firmware/platforms/stm32/gpio/`.** Pin code to port and pin, the port
   clock, alternate function, output, input with pull, and release to
   analog. Taken from octospi's local `setAf`. README. Tests: native, on a
   register shim.
3. **`firmware/platforms/stm32/tim/`.**
   - Pure math: prescaler and reload for a frequency at the counter width,
     duty to compare value, servo ticks scaled to the resolution, the ICxF
     and CKD choice (D-156), and the 16-bit delta extension (D-157).
   - The per-MCU unit table (base, bus enable, width, channels, advanced),
     chosen by the CMake source list (`tim_units_h72x.cpp`), never by
     `#ifdef`.
   - The timer registry: a setup-time mutex, shared PWM timers at one
     frequency with a reference count, and encoders owning their timer. It
     refuses what the `hwcaps` checker refuses.
   - PWM channels start forced. `write()` touches only CCRx (the backend
     adds the DIR pin's BSRR). `forceLow()` and `releaseForce()` change OCxM
     with a CCMRx read-modify-write under PRIMASK (D-67). Advanced timers get
     MOE at start (D-158).
   - Encoder mode on CH1 and CH2, with the filter and pull-ups.
   - Tests: native math tests, and register-shim tests like
     `stm32_timer_service_tests`: a force leaves the other channel's bits,
     `write()` touches only CCRx, MOE, CCPC and break bits, sharing and
     release, encoder setup. README.
4. **Backends and registration.** `firmware/platforms/stm32/module_adapters/`
   with `openPwmDir`, `openQuadrature` and `openServoPwm` (a servo's
   `ledc_timer` must be none). The H723 build adds `pwm_dir.cpp`,
   `quadrature.cpp`, `hardware_types.cpp` and `mod_servo`, and
   `core_config.cpp` registers the three types. An additive warning diag
   `EncoderGlitchCapped` (D-156), regenerated. The native motor fake loses
   its S3-only counts. The WeAct board YAML comment and its generated docs.
   `H723_INPUTS` gains the component directories the H723 compiles.
5. **Rule and docs.** The force rule in `firmware/components/CLAUDE.md`
   (D-67), `mod_motor/README.md`, `esp_idf/motor_hal/README.md` and the
   header comments; `firmware/platforms/stm32/README.md` and the H723
   target README.
6. **HIL bare cases (D-159).** `[boards.h723.harness.roles]` in the
   inventory (STM32 pin names, each declared unconnected), its tests and
   `docs/bench.example.toml`. H723 cases in the bare suite: `pwm_dir` open
   loop, and two motors on one timer where one stays forced while the other
   releases (signals `applied_duty` and `forced`); servo pulses
   (`applied_pulse_us`, `output_active`); a quadrature count that stays 0 on
   floating pins; refusals at SET (`UnitBusy`, `FrequencyConflict`, TIM5
   `InvalidUnit`); the layout restored. Tests: `hil-unit`.
7. **Bench under per-run approval, then the qualification.**
   - B0: Tarun confirms the chosen WeAct pins are physically unconnected;
     the roles come from the board's pin table.
   - B1: `hil.py run --board h723 --suite bare`, asked for each run, with the
     board unloaded, disarmed and the drive supply off, until two runs pass.
   - B2: the H723's standing approval wording in `docs/bench.md` and the
     root `CLAUDE.md`, and the stale "(M10)" recovery line in
     `docs/bench.md`. Hardware log rows, the checklist (M8's fixture-timed
     checks move to M10b) and the board state.
8. **Finish.** The PR description complete, status row `in review`, PR
   ready.

## Gate

Locally at zero warnings: `fw-h723`, `native`, `gen` and `hil-unit`, and
`quick` before pushing. CI runs what `--affected` selects. `fw-h723` runs
once on Windows because its inputs change. `aux-f411` doesn't exist yet. On
the bench: two passing B1 runs under per-run approval, then B2.

## Exit criteria

- The H723 registers `pwm_dir`, `quadrature` and `servo_pwm`.
- Native tests cover the timer math, the registry, the force and the
  encoder setup.
- The bare suite passes on the WeAct and restores the board.
- The H723's standing approval wording is in place.
- M10b is scoped in the roadmap with the measured checks it owns.
