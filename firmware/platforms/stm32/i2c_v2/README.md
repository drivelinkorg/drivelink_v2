# STM32 I2C v2 master

`stm32_i2c` drives the I2C v2 IP (the H7, F7, G4 and L4 peripheral) as an
interrupt-driven master (multi_controller/D-164). It owns one unit per `Master`; the caller
sets the pins to open-drain alternate function (`stm32_gpio`) in the
`open()` callback, after the unit is claimed and before PE is set. The
caller computes TIMINGR with `i2cTiming()`.

## Parts

- `timing` (`include/stm32_i2c/timing.hpp`) is pure arithmetic with native
  tests. `i2cTiming(kernel_hz, scl_hz)` picks PRESC, SCLDEL, SDADEL, SCLH and
  SCLL from RM0468's timing formulas and the I2C-bus limits of the mode the
  clock falls in, with the analog filter on and no digital filter. The SCL
  period is filled assuming zero rise and fall time, so the bus never runs
  faster than asked; `max_hz` is that fastest rate. With the worst-case
  analog-filter delay (DS13313 tAF up to 260 ns) no fast-mode-plus timing
  meets the hold window, so 1 MHz is refused; DriveLink uses 100 to 400 kHz.
- `master` (`include/stm32_i2c/master.hpp`) is the transfer state machine on
  the event and error interrupts, at priority 6.
- The unit table (`src/i2c_units_<line>.cpp`) lists the MCU line's units:
  register base, APB1 or APB4 enable bit and the two IRQ numbers. The target
  names the file in `DRIVELINK_STM32_I2C_UNITS` (the H723 uses
  `i2c_units_h72x.cpp`) and the FreeRTOS library in
  `DRIVELINK_STM32_I2C_RTOS`. The table checks the driver's register names
  (`priv_include/stm32_i2c/i2c_regs.hpp`) against CMSIS.
- `notify_freertos.cpp` is the wait: a task notification on index 1, because
  index 0 carries the periodic task's wake-ups. The H723's FreeRTOSConfig.h
  sets `configTASK_NOTIFICATION_ARRAY_ENTRIES` to 2.

## A transfer

`transfer(address, timingr, tx, rx, timeout_ms)` writes `tx`, then, if `rx`
is nonempty, sends a repeated START and reads `rx`. It blocks the calling
task until STOPF, an error or the timeout.

- TIMINGR is rewritten only when it changes, with PE cleared (RM0468).
- The driver loads the first byte of a write into TXDR before START, as
  described in [ES0491 Rev 9 §2.18.4](https://www.st.com/resource/en/errata_sheet/dm00625312-stm32h72xx73xx-device-errata-stmicroelectronics.pdf#page=29).
  The driver writes subsequent bytes on TXIS.
- Above 255 bytes a phase goes on with RELOAD: each TCR loads the next
  NBYTES. The last phase sets AUTOEND, so the hardware sends STOP; a write
  before a read ends at TC, where the driver sets the repeated START.
- A NACK (address or data) gives `kErrIo`. The master sends STOP by itself
  and the driver flushes TXDR; STOPF ends the transfer.
- Arbitration loss gives `kErrIo` and a PE cycle.
- A bus error (BERR) is cleared and counted (`busErrors()`), and the
  transfer goes on: ES0491 §2.18.2 says the H723 can flag BERR spuriously
  (Tarun's call in M11, recorded in multi_controller/D-164).
- A timeout gives `kErrTimeout`. Clearing PE for more than three APB cycles
  is the RM0468 software reset: it stops the transfer, releases SCL and SDA
  and clears the flags. `unitResets()` counts these.

No allocation, and no wait outside `transfer()`. Bus recovery (nine SCL
clocks on a stuck SDA) is the `bus_master` layer's, which owns the pins.

## Tests

- `firmware/test/native/tests/test_stm32_i2c_timing.cpp`: 100 and 400 kHz
  from 120 MHz (and the aux range from other kernel clocks) against tLOW,
  tHIGH, tSU;DAT and the SDADEL window, and the refused cases.
- `firmware/test/native/tests/test_stm32_i2c_driver.cpp`: the driver on a
  register shim (`tests/stm32_i2c_shim`) with a byte-level bus and slave
  model that raises the ISR flags and checks each is served. It covers 1-,
  54- and 276-byte reads, writes up to 300 bytes, NACK on the address and
  mid-write, a timeout that resets PE, BERR followed by completion or
  timeout, ARLO, and open with pins configured before PE, close and the
  refusal of a taken unit.
