# STM32 module backends

These backends implement the pin module seams on the STM32 TIM driver
([`../tim`](../tim/README.md)) and the GPIO helper
([`../gpio`](../gpio/README.md)):
- `mod_motor/hardware.hpp`: `openPwmDir`, `openQuadrature`
- `mod_servo/hardware.hpp`: `openServoPwm`
- `mod_aux_link/reset_line.hpp`: `openResetLine` (`src/reset_line_stm32.cpp`),
  the aux's NRST line: an open-drain output with no pull, released (its
  latch loaded high) before the pin becomes an output, and back to analog
  (high-Z) when closed. A pin outside the MCU's table gives `kErrInvalidArg`.

The H723 registers `actuator.pwm_dir`, `feedback.quadrature` and
`actuator.servo_pwm` on them. The F411 aux links them under the runtime's
seam `Hal` (`aux_controller/runtime/`, Phase 9c), reserving TIM5.

A layout's `unit` names the timer (TIMn). The backend looks up each pin's
channel and alternate function on that timer in the MCU's `hwcaps` pin table
(`findAltFunc`). It never picks a unit. A pin that can't serve the function
on that timer is refused with `kErrInvalidArg` (-22). A taken channel, a
timer at another frequency, a timer an encoder owns, or a timer the board
reserves (TIM5 on the H723) is refused with `kErrBusy` (-16). The SET checker
refuses the same layouts before they reach the backend.

## Behaviour

- **PWM+DIR.**
  - The output opens forced low. DIR is a push-pull GPIO that starts low.
  - `write()` sets DIR (high for a negative duty, unchanged at zero), then
    the channel's compare (CCRx only).
  - The force and the release are the channel's OCxM, changed with
    interrupts masked (multi_controller/D-67).
  - Outputs on one timer share it at one PWM frequency.
  - Closing forces the output low and returns the PWM pin to analog (high-Z).
    DIR stays driven, as on the S3.
- **Quadrature.**
  - x4 decoding on the timer's CH1 and CH2. A on CH2 negates the count.
  - A 16-bit timer's count is extended to int32 on each read (multi_controller/D-157).
  - A `glitch_ns` above the longest input filter (3.73 µs) opens with
    that filter. `glitchCapped()` reports it, and the module raises
    `feedback_quadrature.EncoderGlitchCapped` once (multi_controller/D-156).
- **Servo.**
  - `ledc_timer` must be none: the timer is its own frequency timer.
  - The backend reports 16-bit duty ticks and scales them to the timer
    period.
  - `writeDuty()` sets the compare and releases the force in one masked
    step, so a concurrent `stop()` lands wholly before or after it.

## Setup

The target calls `setMcu()` once at startup, with the board's MCU and before
any module starts. Before that call every open fails. The STM32
[`bus_master`](../bus_master/README.md) reads the same table through
`isMcuPin()` and `findAltFunction()`.

## Tests

The driver underneath is tested natively on a register model
(`firmware/test/native/tests/test_stm32_tim_driver.cpp`). The module logic
is tested with the fake backends (`fake_motor_hw`, `fake_servo_hw`). The
backends themselves run on the board in the HIL bare suite.
