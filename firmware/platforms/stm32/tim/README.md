# STM32 TIM driver

`stm32_tim` runs STM32 general-purpose and advanced timers (the TIM v2 IP shared
by the F4, G4 and H7, multi_controller/D-6) as PWM output channels and
quadrature encoder counters. The caller names the timer, the channel and the
pin's alternate function, normally from `hwcaps` (`findAltFunc`). The driver
never picks a unit itself.

## Source map

| File | Holds |
|---|---|
| [`tim_math.hpp`](include/stm32_tim/tim_math.hpp) | Pure arithmetic, below |
| [`timer.hpp`](include/stm32_tim/timer.hpp) | `PwmChannel`, `EncoderCounter` and the claims on each timer |
| `src/tim_units_<line>.cpp` | The MCU line's timers |

**Arithmetic:**

- `timeBaseFor()` picks PSC and ARR for a frequency: the smallest prescaler
  whose period fits the counter, which gives the finest duty steps.
- `dutyToCompare()` and `scaleTicks()` turn a duty or servo ticks into a compare
  value.
- `inputFilterFor()` picks the encoder input filter (multi_controller/D-156).
- `CountExtender` extends a 16-bit count (multi_controller/D-157).

**Unit table:** each timer's register base, bus, RCC enable and reset registers
and bit, channels, counter width, main output (BDTR) and encoder support.

- The driver takes the RCC registers from it, so it names no family's RCC
  layout.
- The target names the file in `DRIVELINK_STM32_TIM_UNITS`; no `#ifdef` selects
  it. The H723 uses `tim_units_h72x.cpp`, the F411 `tim_units_f411.cpp`
  (TIM1..TIM5, TIM9..TIM11).
- It also checks the driver's register bit names
  ([`tim_regs.hpp`](priv_include/stm32_tim/tim_regs.hpp)) against CMSIS.

## Sharing

- PWM channels of one timer share it at one frequency (multi_controller/D-67).
  A channel asking for another frequency, a channel already taken, or a timer an
  encoder owns is refused with `kErrBusy`. The last channel to close stops the
  timer and gates its clock.
- An encoder owns its timer.
- `reserve()` keeps a timer from every `open()`. The board's TIM5, the system
  clock, is reserved this way (multi_controller/D-110).

## The force

- A channel opens forced low: OCxM is set to "force inactive" before the channel
  and the pin are enabled, so the pin goes from high-Z to low.
- `forceLow()` and `releaseForce()` change OCxM through a CCMRx
  read-modify-write with interrupts masked. On a single-core MCU no other
  channel's force can interleave with it (multi_controller/D-67).
- `setCompare()` writes only CCRx, so a force holds whatever it writes. A
  release takes effect at the next compare change (RM0468, PWM mode).
- `writeAndRelease()` sets CCRx and PWM mode in one masked step. The servo uses
  it, so a concurrent `forceLow()` lands wholly before or after it.
- OCxM is never preloaded. CR2.CCPC stays 0, its reset value, and RM0468
  TIMx_CR2 says that with CCPC = 0, CCxE, CCxNE and OCxM aren't preloaded.
- Advanced timers (TIM1/8/15/16/17) get BDTR.MOE once, when the timer starts,
  with break inputs off and OSSR/OSSI 0 (multi_controller/D-158). MOE is never
  used as a force. Complementary outputs (CHxN) aren't supported.

## Encoders

Encoders use x4 decoding (SMS = 0011) on CH1 and CH2. When phase A is on CH2,
`swapped` negates the count.

- **Start.** `open()` first switches the pins to the timer, with their pulls. It
  lets them settle for 10 µs plus the applied filter, timed by the timer itself
  as a plain counter, and only then starts encoder mode at 0. A pin rising to
  its pull-up after the start would count.
- **Input filter (multi_controller/D-156).** `glitch_ns` picks the shortest
  filter (ICxF with CR1.CKD) that always rejects pulses shorter than that.
  - A filter of N samples passes a transition after N equal samples, so it only
    guarantees N − 1 sample periods; `filter().applied_ns` reports that.
  - Above the longest filter's 3.73 µs at 240 MHz, the longest is used and
    `filter().capped` is set. The encoder still opens.
- **Count width (multi_controller/D-157).** On 16-bit timers `read()` extends
  the count by the signed difference since the previous read. That holds while
  fewer than 32,768 counts pass between reads, with one reader. 32-bit timers
  (TIM2) read the count directly.

## Constraints

- The target calls `setClocks()` once with the timer kernel clocks, before any
  `open()`.
- `open()` and `close()` are setup calls, never for real-time paths. They claim
  the timer with interrupts masked and don't allocate, so any task may call
  them. A PWM `open()` writes its registers under that mask too. An encoder's
  `open()` configures its claimed timer partly outside it and busy-waits for the
  settling, with a bounded spin.

## Errors

The H723's errno-like numbers:

- `kErrInvalidArg` (-22): no such unit or channel, a bad pin or alternate
  function, or a frequency the timer can't make.
- `kErrBusy` (-16): the unit, channel or frequency is taken.

## Tests

In `firmware/test/native/tests/`:

- `test_stm32_tim_math.cpp` covers the arithmetic.
- `test_stm32_tim_driver.cpp` runs the driver and the GPIO helper on the
  [H723 register model](../../../test/native/tests/stm32_model/README.md) with a test unit table.
  The model holds them to RM0468's rules, and an encoder's inputs rise to their
  pull-ups in model time.
- `test_stm32_f4_tim_driver.cpp` runs them on the F411 model there: ST's
  `stm32f411xe.h` layout and RM0383's rules.
- `test_stm32_f411_tim_units.cpp` checks the F411 table against the `hwcaps`
  `stm32f411ceux` pins: every timer a pin names is in the table with enough
  channels, and its encoder timers match.
