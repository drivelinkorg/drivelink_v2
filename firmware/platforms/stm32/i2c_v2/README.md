# STM32 I2C v2 master

`stm32_i2c` drives the I2C v2 IP (the H7, F7, G4 and L4 peripheral) as an
interrupt-driven master (multi_controller/D-164). The H723's
[`bus_master`](../bus_master/README.md) uses it. Each `Master` owns one unit.

## Source map

| File | Holds |
|---|---|
| [`timing.hpp`](include/stm32_i2c/timing.hpp) | `i2cTiming()`, pure arithmetic |
| [`master.hpp`](include/stm32_i2c/master.hpp) | The transfer state machine on the event and error interrupts, priority 6 |
| `src/i2c_units_<line>.cpp` | The MCU line's units: register base, APB1 or APB4 enable bit, the two IRQ numbers |
| [`notify_freertos.cpp`](src/notify_freertos.cpp) | The wait |

- The target names the unit table in `DRIVELINK_STM32_I2C_UNITS` (the H723 uses
  `i2c_units_h72x.cpp`) and the FreeRTOS library in `DRIVELINK_STM32_I2C_RTOS`.
  The table checks the driver's register names
  ([`i2c_regs.hpp`](priv_include/stm32_i2c/i2c_regs.hpp)) against CMSIS.
- The wait is a task notification on index 1, because index 0 carries the
  periodic task's wake-ups. The shared FreeRTOS config sets
  `configTASK_NOTIFICATION_ARRAY_ENTRIES` to 2 for it.

## Timing

`i2cTiming(kernel_hz, scl_hz)` picks PRESC, SCLDEL, SDADEL, SCLH and SCLL from
RM0468's timing formulas and the I2C-bus limits of the mode the clock falls in,
with the analog filter on and no digital filter. The caller passes the TIMINGR
value to `transfer()`.

- The SCL period is filled assuming zero rise and fall time, so the bus never
  runs faster than asked; `max_hz` is that fastest rate.
- With the worst-case analog-filter delay (DS13313 tAF up to 260 ns) no
  fast-mode-plus timing meets the hold window, so 1 MHz is refused. DriveLink
  uses 100 to 400 kHz.

## Opening

The caller sets the pins to open-drain alternate function (`stm32_gpio`) in the
`open()` callback, which runs after the unit is claimed and before PE is set.

## A transfer

`transfer(address, timingr, tx, rx, timeout_ms)` writes `tx`, then, if `rx` is
nonempty, sends a repeated START and reads `rx`. It blocks the calling task until
STOPF, an error or the timeout. A timeout costs one wait, at most `timeout_ms`
rounded up to whole ticks, plus one tick; the wait can end up to a tick sooner. A
stray wake-up with the transfer still pending starts the wait again, once.

`timeout_ms` must cover the whole transfer, both phases included: a slower one ends
in `kErrTimeout`. With the 10 ms tick, 10 waits 10 to 20 ms and 20 waits 20 to
30 ms. A 54-byte write with a 102-byte read takes about 14.4 ms at 100 kHz, so it
needs 20.

- TIMINGR is rewritten only when it changes, with PE cleared (RM0468).
- The driver loads the first byte of a write into TXDR before START, as
  described in
  [ES0491 Rev 9 §2.18.4](https://www.st.com/resource/en/errata_sheet/dm00625312-stm32h72xx73xx-device-errata-stmicroelectronics.pdf#page=29),
  and the following bytes on TXIS.
- Above 255 bytes a phase goes on with RELOAD: each TCR loads the next NBYTES.
  The last phase sets AUTOEND, so the hardware sends STOP. A write before a read
  ends at TC, where the driver sets the repeated START.

| Event | Result |
|---|---|
| NACK, on the address or data | `kErrIo`. The master sends STOP by itself, the driver flushes TXDR, and STOPF ends the transfer |
| Arbitration loss | `kErrIo` and a PE cycle |
| Bus error (BERR) | Cleared and counted (`busErrors()`), and the transfer goes on: the H723 can flag BERR spuriously (ES0491 §2.18.2, multi_controller/D-164) |
| Timeout | `kErrTimeout` and a PE cycle |
| BUSY still set before a START | A PE cycle, then the transfer runs. A glitch on the lines can leave it set with no STOP to come |

A PE cycle clears PE for more than three APB cycles, the RM0468 software reset.
It stops the transfer, releases SCL and SDA and clears the flags.
`unitResets()` counts them.

## Constraints

- No allocation, and no wait outside `transfer()`.
- Bus recovery (nine SCL clocks on a stuck SDA) belongs to the `bus_master`
  layer, which owns the pins.

## Tests

In `firmware/test/native/tests/`:

- `test_stm32_i2c_timing.cpp`: 100 and 400 kHz from 120 MHz (and the aux range
  from other kernel clocks) against tLOW, tHIGH, tSU;DAT and the SDADEL window,
  and the refused cases.
- `test_stm32_i2c_driver.cpp`: the driver on the
  [H723 register model](../../../test/native/tests/stm32_model/README.md), which holds it to
  RM0468's rules, with a byte-level bus and slave model that raises the ISR
  flags and checks each is served. It covers the number of waits for a timeout
  and for a stray wake-up, a transfer that completes as its wait times out,
  1-, 54- and 276-byte reads, writes
  up to 300 bytes, NACK on the address and mid-write, a timeout that resets PE,
  a stale BUSY, BERR followed by completion or timeout, ARLO, open with pins configured before
  PE, close, and the refusal of a taken unit.
