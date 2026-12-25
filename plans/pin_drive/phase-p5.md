# P5 — Bench

The plan for phase P5 of [Pin drive](roadmap.md#p5--bench), agreed with the user on
2026-12-25. Progress, validation results, bench measurements and the handoff live in the
PR description. It completes every hardware check deferred by P2, P3 and P4 (D-13, D-19).

**Goal:** confirm every drive setting, register value, compensation cell, live update,
real SPI clock in the GUI, and F411 bootloader path on physical hardware across all four
boards (ESP32-S3 main, WeAct STM32H723, ESP32-S3 aux, WeAct Black Pill STM32F411), fix
anything hardware exposes, and restore the bench cleanly.

**Not in scope:** measuring signal integrity or bit-error rates (D-13), new wire protocol
changes without explicit approval, or editing the user guide.

## Register-read methods (unmodified normal images)

- **STM32H723 and STM32F411:** ST-Link SWD hot-plug reads through
  `STM32_Programmer_CLI -c port=SWD mode=HOTPLUG -r32 <addr> <bytes>`.
- **ESP32-S3 (main and aux):** USB-Serial-JTAG reads through `tools/jtag.py print`
  (with the board bare and disarmed; reboot after JTAG before any armed step).

## Verified register addresses

| MCU | Register | Address | Fields checked | Source |
|---|---|---|---|---|
| STM32H723 | `GPIOx->OSPEEDR` | `0x58020008 + port*0x400` | `2*pin` (`00` low .. `11` very_high) | `vendor/cmsis_device_h7/Include/stm32h723xx.h` |
| STM32H723 | `SYSCFG->CCCSR` | `0x58000420` | `EN` bit 0, `CS` bit 1 (0), `READY` bit 8, `HSLV` bit 16 (0) | `vendor/cmsis_device_h7/Include/stm32h723xx.h` |
| STM32H723 | `RCC->CR` | `0x58024400` | `HSION` bit 0, `HSIRDY` bit 2, `CSION` bit 7, `CSIRDY` bit 8 | `vendor/cmsis_device_h7/Include/stm32h723xx.h` |
| STM32F411 | `GPIOx->OSPEEDR` | `0x40020008 + port*0x400` | `2*pin` (`00` low .. `11` very_high) | `vendor/cmsis_device_f4/Include/stm32f411xe.h` |
| STM32F411 | `SYSCFG->CMPCR` | `0x40013820` | `CMP_PD` bit 0, `READY` bit 8 | `vendor/cmsis_device_f4/Include/stm32f411xe.h` |
| ESP32-S3 | `IO_MUX_GPIO<n>_REG` | `0x60009004 + 4*n` | `FUN_DRV` bits `[11:10]` (bits 0 and 1 swapped on GPIO17/18) | IDF 5.5.2 `soc/reg_base.h`, `soc/io_mux_reg.h`, `hal/gpio_ll.h` |

## Pins and approvals

Every flash, pin-driving run, and harness change asks for the user's approval before
running ([docs/bench.md](../../docs/bench.md)).

- **ESP32-S3 main (`COM3`, unconnected inventory pins):** `bus.spi` (`sclk=12, mosi=11,
  miso=13, cs0=10, boot0=14`), `bus.i2c` (`sda=4, scl=5, boot0=15`), `actuator.pwm_dir`
  (`pwm=6, dir=7`), `actuator.servo_pwm` (`pwm=47`), `link.aux` `nrst=21`.
- **WeAct STM32H723 (`COM10`, unconnected bare pins / M11 aux harness):** `actuator.pwm_dir`
  (`pwm=PB0, dir=PC0`), `actuator.servo_pwm` (`pwm=PA10`), `bus.spi` (`sclk=PB13,
  mosi=PB15, miso=PB14, cs0=PB12, boot0=PD5`), `bus.i2c` (`sda=PB9, scl=PB8, boot0=PD5`),
  `link.aux` `nrst=PD10`.
- **ESP32-S3 aux (`COM5`):** SPI link `miso=13`, I2C link `sda=4, scl=5`; channel outputs
  `actuator.aux_pwm_dir` (`pwm=1, dir=2`), `actuator.aux_servo_pwm` (`pwm=8`).
- **STM32F411 aux (`COM13`):** SPI link `miso=PB14`, I2C link `sda=PB3, scl=PB10`; channel
  outputs `actuator.aux_pwm_dir` (`pwm=PA6, dir=PA5`), `actuator.aux_servo_pwm` (`pwm=PA8`).

## Steps

1. **Plan commit and draft PR.** Write `phase-p5.md`, link it from `roadmap.md`, set P5
   `in progress` in `status.md`, push `pin_drive-phase-p5`, open the draft PR into `main`.
2. **Bench runner and GUI live-clock bench test.**
   - Add `host/test/pin_drive_bench.py` supporting `main-bare`, `aux-drive` and
     `f411-boot` modes, lock handling, ST-Link SWD (`STM32_Programmer_CLI -c port=SWD
     mode=HOTPLUG -r32`) and ESP32-S3 JTAG (`tools/jtag.py`) register readers, and layout
     restoration on exit.
   - Add `host/test/test_pin_drive_bench.py` covering register decoding (H723, F411, S3
     including the GPIO17/18 swap), `SYSCFG_CCCSR`/`CMPCR` checks, and flow/restore logic.
   - Add `benchDrive` in `host/gui/tests/test_drive.cpp` (gated by
     `DRIVELINK_GUI_BENCH_ENDPOINT`) verifying real `bus.spi` `actual_clock_hz` and
     below-rating warnings on Layout (`bus.spi`) and Aux (`miso.drive`) against the live
     H723.
   *Tests:* `python tools/unit_tests.py host/test/test_pin_drive_bench.py`,
   `python tools/dev.py host test gui-drive`.
3. **Build host binaries and firmware images.** Build Windows host (`drivelink-cli`, GUI
   and `gui_drive_tests`), S3 `r8-xip` normal/bench, H723 normal, S3 aux (`spi`, `i2c`),
   F411 (`spi`, `i2c`), and the pre-PIN_DRIVE F411 bootloader (from the parent of #385).
4. **Bare-board bench runs (S3 main and H723, aux lines disconnected).**
   - **B0 (regressions):** flash current normal images onto S3 (`COM3`) and H723 (`COM10`);
     run `hil.py run --suite bare-bench` (S3), `hil.py run --board h723 --suite bare`
     (H723), and `aux_bus_bench.py --main h723 --confirm-bare-board`.
   - **B1 (S3 main):** run `pin_drive_bench.py main-bare --board s3` with JTAG register
     reads over native USB (`COM4`) for `auto` and one override on every configurable
     output pin, live change, `LockedWhileArmed`, and `SAVE` + reboot.
   - **B2 (H723 main, compensation cell and GUI live SPI clock):** run
     `pin_drive_bench.py main-bare --board h723` with ST-Link SWD hot-plug reads of
     `OSPEEDR` for `auto` and one override on every pin, live change, and `SAVE` + reboot.
     Set `high` and read `SYSCFG_CCCSR` (`EN=1`, `CS=0`, `HSLV=0`, bit 8 `READY`) and
     `RCC_CR` (`CSION`/`CSIRDY`); if `READY` does not set with CSI alone, test with HSI
     and fix `enableCompensation()` or take the decision to the user. Verify QSPI NOR
     read/write (`SAVE` + reboot + readback + restore) while compensation is on. Run
     `gui_drive_tests.exe benchDrive` against the live H723 (`bus.spi` 15 MHz -> 10 MHz
     actual and 20 MHz actual -> `low` warning) and confirm Layout and Aux visually in
     the GUI window.
5. **Wired aux bench runs (H723 + S3 aux and F411, SPI and I2C).**
   - **B3 (H723 + S3 aux):** on the M11 SPI and I2C harness, run
     `pin_drive_bench.py aux-drive --main h723 --aux s3 --transport spi|i2c`: default and
     override register reads on link roles and channel outputs (H723 via ST-Link SWD, S3
     aux via JTAG), live change on main and aux link pins, I2C reopen keeping main levels,
     aux restart returning to default then setting, `SAVE` + reboot, and `LinkDown`
     recovery if a level breaks the link.
   - **B4 (H723 + F411):** on the F411 SPI2 and I2C2 harness, run
     `pin_drive_bench.py aux-drive --main h723 --aux f411 --transport spi|i2c`: ST-Link
     SWD reads of F411 `OSPEEDR` and `SYSCFG_CMPCR` (`READY` bit 8 at `high`) on link
     roles and channel outputs, live change, I2C reopen keeping main levels, aux restart,
     `SAVE` + reboot, and `LinkDown` recovery if triggered.
   - **B5 (F411 bootloader):** run `pin_drive_bench.py f411-boot` over SPI (and I2C):
     update with a changed link drive level (confirmed by SWD register read and completed
     update), and update of an F411 running the pre-PIN_DRIVE bootloader (runs at defaults
     with `DriveNotApplied` raised and completes cleanly).
6. **Restore, record, validate and review.** Restore all boards to normal firmware and
   saved disarmed `1000/100 Hz` layouts, revert local inventory edits, record every run
   in `plans/hardware-log.md` and `plans/hardware-checklist.md`, run closest unit tests
   and `python tools/validate.py quick`, ask for review mode, and mark the PR ready.

## Gate

- Closest unit tests (`test_pin_drive_bench.py`, `gui-drive`, plus tests for any bench
  fix), `python tools/validate.py quick`, and affected CI jobs (`ci:full` only if a bench
  fix changes device firmware or shared protocol/hwcaps).
- Bench steps B0 to B5 passing on `desk-1` (any blocked step deferred to
  [hardware-checklist.md](../hardware-checklist.md) with pass criteria).

## Exit criteria

- P2 and P3 bare-board regressions pass on the ESP32-S3 main and STM32H723.
- Default (`auto`) and one override on every configurable output and link pin on S3 main,
  H723, S3 aux and F411 (SPI and I2C) are confirmed by register read and a working link
  or output.
- Live changes, I2C reopen preservation, aux restart default-then-setting transition, and
  `SAVE` + reboot pass.
- H723 and F411 compensation-cell `READY` bits are confirmed (with H723 QSPI NOR verified
  while enabled) or fixed/decided with the user.
- Real H723 SPI clock reaches the GUI on Layout (`bus.spi`) and Aux (`miso.drive`), with
  the below-rating warning confirmed by `benchDrive` and visually.
- F411 bootloader updates pass with a changed link level and from a pre-PIN_DRIVE
  bootloader (`DriveNotApplied`).
- All boards are restored to normal firmware and disarmed saved layouts, with results
  recorded in `plans/hardware-log.md`, `plans/hardware-checklist.md` and the PR.
