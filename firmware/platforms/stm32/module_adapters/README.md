# STM32 module backends

The pin modules' hardware seams on the STM32 [TIM driver](../tim/README.md) and
[GPIO helper](../gpio/README.md). The H723 registers `actuator.pwm_dir`,
`feedback.quadrature` and `actuator.servo_pwm` on them; the F411 aux links them
under the [aux runtime](../../../../aux_controller/runtime/README.md)'s `Hal`.

| Seam | Functions | Source |
|---|---|---|
| `mod_motor/hardware.hpp` | `openPwmDir`, `openQuadrature` | [`motor_hw_stm32.cpp`](src/motor_hw_stm32.cpp) |
| `mod_servo/hardware.hpp` | `openServoPwm` | [`servo_hw_stm32.cpp`](src/servo_hw_stm32.cpp) |
| `mod_aux_link/reset_line.hpp` | `openResetLine` | [`reset_line_stm32.cpp`](src/reset_line_stm32.cpp) |
| `pin_drive/pin_drive.hpp` | `set`: the pin's OSPEEDR, and the compensation cell for a level that needs it | [`pin_drive_stm32.cpp`](src/pin_drive_stm32.cpp) |
| Pin lookups | `setMcu`, `findTimerPin`, `isMcuPin`, `findAltFunctions` | [`pins.cpp`](src/pins.cpp) |

## Units and pins

- A layout's `unit` names the timer (TIMn). The backend looks up each pin's
  channel and alternate function on that timer in the MCU's `hwcaps` pin table
  (`findAltFunc`). It never picks a unit.
- `kErrInvalidArg` (-22): a pin that can't serve the function on that timer, or
  a reset pin outside the MCU's table.
- `kErrBusy` (-16): a taken channel, a timer at another frequency, a timer an
  encoder owns, or a timer the target reserved (TIM5 on both targets).
- The SET checker refuses the same layouts before they reach the backend.

## PWM and DIR

- The output opens forced low. DIR is a push-pull GPIO that starts low.
- `write()` sets DIR (high for a negative duty, unchanged at zero), then the
  channel's compare (CCRx only).
- The force and the release are the channel's OCxM, changed with interrupts
  masked (multi_controller/D-67).
- Outputs on one timer share it at one PWM frequency.
- Closing forces the output low and returns the PWM pin to analog (high-Z). DIR
  stays driven, as on the S3.

## Quadrature

- x4 decoding on the timer's CH1 and CH2. A on CH2 negates the count.
- A 16-bit timer's count is extended to int32 on each read
  (multi_controller/D-157).
- A `glitch_ns` above the longest input filter (3.73 µs) opens with that filter.
  `glitchCapped()` reports it, and the module raises
  `feedback_quadrature.EncoderGlitchCapped` once (multi_controller/D-156).

## Servo

- `ledc_timer` must be none: the timer is its own frequency timer.
- The backend reports 16-bit duty ticks and scales them to the timer period.
- `writeDuty()` sets the compare and releases the force in one masked step, so a
  concurrent `stop()` lands wholly before or after it.

## Aux reset line

The aux's NRST line is an open-drain output with no pull. Its latch is loaded
high, released, before the pin becomes an output. Closing releases the line and
returns the pin to analog (high-Z).

## Setup

The target calls `setMcu()` once at startup with the board's MCU, before any
module starts. Until then every open fails. The STM32
[`bus_master`](../bus_master/README.md) reads the same table through
`isMcuPin()` and `findAltFunctions()`.

## Tests

- The driver underneath runs on a register model
  (`firmware/test/native/tests/test_stm32_tim_driver.cpp`), which also covers
  the pin lookups.
- The module logic runs on the fake backends (`fake_motor_hw`, `fake_servo_hw`).
- The motor, encoder, servo and reset line backends run on the
  [H723 register model](../../../test/native/tests/stm32_model/README.md) in `test_stm32_joining.cpp`:
  DIR before the duty, the encoder's direction with A on either channel, a capped
  filter, two outputs on one timer, the servo's scaling and stop.
- On the board they run in `tools/hil.py run h723 outputs`.
