# M11 — H723 buses

Approved on 2026-12-16. M11 adds `bus.i2c`, `imu.bno055`, `bus.spi` and
`link.aux` to the STM32H723 (WeAct MiniSTM32H723), with the S3 aux devkit
as the peer on SPI and on I2C (roadmap M11; design §4, §9, §12; D-47, D-74,
D-80).

Base: `origin/main` at `d60e079d`. The estimate is about 3,900 changed
lines: code ~1,750, tests ~900, host ~500, docs ~750. It stays one phase
(D-168). Difficulty 8/10, importance 7/10.

The phase runs in two sessions (D-168):
- **Session A (cloud, no hardware):** all the code, tests and docs,
  until every CI job is green. It marks the PR ready with the Session B
  checklist in its description.
- **Session B (Tarun's PC):** builds, flashes and runs the bench. It pushes
  fixes and results to the same branch. The PR merges only after
  Session B passes.

## Decisions

D-163 to D-168 in [decisions.md](decisions.md):
- PLL2 at 80 MHz for the SPI kernel clocks.
- An interrupt-driven I2C master, and a DMA SPI master with software chip
  selects and a per-unit slot queue. SPI6 is unsupported.
- A platform-neutral BNO055 bus adapter.
- The bench wiring: SPI2, I2C1 on PB8/PB9 with 2 kΩ pull-ups, and the aux
  reset on PD10. An H723 main may have an aux.
- A Kconfig option for the S3 aux's assumed I2C clock.
- The two-session workflow.

## Facts checked in planning

- **No STM32 bus code exists.** `firmware/platforms/stm32/` has no
  `i2c_v2/` or `spi_h7/`.
- **The H723 registers 8 types** in
  `firmware/targets/stm32h723/src/core_config.cpp`. The target's
  CMakeLists lists only `mod_imu_bno055/src/state.cpp` from the bus
  modules.
- **The interfaces.** `firmware/components/bus_master/include/bus_master/`
  (`I2cMaster`, `SpiMaster`, `Boot0`, `clockI2cClear`, `spiEdgeTime`,
  `retireSpiDevice`) are the interfaces to implement.
  `firmware/platforms/esp_idf/bus_master_idf/` is the S3 implementation.
  `mod_bus/src/bus_{spi,i2c}.cpp` already build natively.
- **The BNO055 adapter.** `module_adapters_idf/src/bus_idf.cpp` (57
  lines) depends on IDF only through `esp_err` codes,
  `coreConfigFromKconfig()` and `vTaskDelay`.
- **I2C and SPI units on the H723VG**, from
  `hwcaps/mcus/mcu_stm32h723vgtx.cpp` and the WeAct board YAML:
  - I2C1 SCL/SDA reach PB8/PB9 (AF4), which are `board_used` on the camera
    header.
  - I2C2 is on PB10/PB11. PB10 is an M10a bare role.
  - SPI2 is on PB13 SCK, PB14 MISO and PB15 MOSI; PB12 is free for CS.
  - SPI1's flash pins are reserved.
  - SPI6 needs the BDMA.
- **Chip selects.** `hwcaps/src/mcu.cpp:94` accepts any GPIO as `spi_cs`
  on a non-matrix MCU, so chip selects are software GPIOs.
- **Clocks.**
  - `kClockPlan` (`firmware/targets/stm32h723/config/target_config.hpp`)
    runs PLL1 only. PLL1Q is 48 MHz for USB and is also the reset default
    kernel clock of SPI1/2/3. PLL2 and PLL3 are off.
  - The loader doesn't compile `src/clocks.cpp`, so a clock-plan change is
    app-only.
- **DMA buffers.** `DRIVELINK_DMA_BUFFER` (`.dma_bss`, D2 SRAM, 32 KB,
  MPU non-cacheable) exists with no users yet. `startup_init.cpp` zeroes
  `.dma_bss`, which covers M6/M7's zeroing note.
- **Interrupts.** The vector table names `DMA1_Stream0_IRQHandler`,
  `I2C1_EV/ER_IRQHandler` and `SPI2_IRQHandler`.
  `configMAX_SYSCALL_INTERRUPT_PRIORITY` is 5; TIM5 and OTG_HS are at 5.
- **The aux image clock.** The S3 aux image hard-codes its assumed I2C
  master clock at 400 kHz (`aux_controller/targets/esp32s3/boards/devkit.hpp:76`).
  Phase 7 lost 16% of exchanges at 400 kHz on jumpers without external
  pull-ups.
- **Bench tools.** `host/test/bench/inventory.py:433` gives an aux only to
  an S3 main. `host/test/aux_hil_bench.py` and `aux_bus_bench.py`
  hard-code S3 pins, units, `COM3` and the S3 device id.

Left for Session A step 2: RM0468, ES0491 and the WeAct schematic (below).

## Session A (cloud) steps

1. **Plan record and draft PR.**
   - This file.
   - Status rows: M10b and M10 to merged; M11 to in progress, D 8 / I 7.
   - The roadmap link and the superseded PLL3 note.
   - D-163 to D-168, and the design §4, §9 and §12 notes.
   - Branch `multi_controller-phase-m11` and its draft PR into `main`.
2. **Primary-source facts.** Record them in design §19 and the PR.
   - RM0468 Rev 3:
     - I2C: the TIMINGR formulas, the analog filter and DNF,
       NBYTES/RELOAD/AUTOEND, and the error flags (NACKF, BERR, ARLO,
       OVR, TIMEOUT).
     - SPI (H7 IP): CFG1, CFG2, CR1, CR2, TSIZE, CSTART, EOT/TXTF, the
       FIFO threshold, the MBR range, AFCNTR (pins stay driven while the
       peripheral is disabled) and SSM/SSI.
     - The DMAMUX1 request ids for SPI1–5 RX/TX, the D2CCIP1R
       SPI123SEL/SPI45SEL encodings, and the PLL2 limits.
   - ES0491: the SPI and I2C errata.
   - WeAct schematic V1.2:
     - Check for pull-ups on CAM_SCL/CAM_SDA (PB8/PB9). Any found are in
       parallel with the 2 kΩ, and the total must stay ≥ 967 Ω.
     - Check that PB8, PB9, PB12–PB15 and PD10 reach the headers.

   If a fact contradicts this plan, stop and put the question in the PR
   description.
3. **GPIO and clocks.**
   - `firmware/platforms/stm32/gpio/` gains an open-drain output, an IDR
     read, the output speed, and the pull on AF pins.
   - `stm32_boot/clock_plan.hpp` gains the SPI and I2C kernel-clock fields
     and their validation. `kClockPlan` turns on PLL2 (P = Q = 80 MHz),
     with `static_assert`s.
   - `src/clocks.cpp` brings up PLL2 and selects `SPI123SEL = pll2_p` and
     `SPI45SEL = pll2_q`.

   Tests: the gpio register-shim cases and the clock-plan validator cases
   (`native`), and `fw-h723`.
4. **I2C driver, `firmware/platforms/stm32/i2c_v2/`.**
   - Pure `i2cTiming(kernel_hz, scl_hz)`.
   - The I2C1–5 unit table: registers, RCC, IRQs, kernel clock.
   - The IRQ state machine: write, then repeated START and read; RELOAD
     above 255 bytes; a task notification with the bounded wait.
   - NACK, ARLO and BERR give Aborted. A timeout disables PE and gives
     Timeout.

   Tests:
   - `test_stm32_i2c_timing.cpp` at 100 and 400 kHz from 120 MHz, within
     the RM0468 tHIGH, tLOW, tSU;DAT and tHD;DAT limits.
   - `test_stm32_i2c_driver.cpp` on a register shim with scripted ISR
     flags:
     - 1-, 54- and 276-byte reads;
     - write only;
     - NACK on the address and mid-write;
     - a timeout that resets PE;
     - open/close and the refusal of a taken unit.
5. **SPI driver, `firmware/platforms/stm32/spi_h7/`.**
   - Pure MBR selection: round down, so 10 MHz from 80 MHz is /8.
   - The SPI1–5 unit table, with a fixed DMA stream pair and DMAMUX ids
     per unit.
   - DMA buffers in `.dma_bss`.
   - The chip select is asserted before CSTART and released at EOT, and a
     per-unit FIFO of pending slots starts the next one from the EOT ISR.
   - `start_us` is read at CS assertion. A pending slot makes `queue`
     return false.
   - `close` with a transfer pending drains within a bound, else abandons
     the slot through `retireSpiDevice`.
   - Modes 0–3. SPI6 is refused.

   Tests:
   - `test_stm32_spi_math.cpp`.
   - `test_stm32_spi_driver.cpp` on the shim:
     - two slots queued back to back run in order;
     - CS order and the timestamp;
     - a busy slot;
     - close while pending;
     - DMA addresses and lengths;
     - the divider;
     - SPI6 refused.
6. **`bus_master` on STM32, the reset line and the shared BNO055 adapter.**
   - `firmware/platforms/stm32/bus_master/` implements `I2cMaster`,
     `SpiMaster` and `Boot0`, with pin checks from the board's `hwcaps`
     table. SPI slot buffers come from a static `.dma_bss` pool sized for
     two open masters.
   - `module_adapters/src/reset_line_stm32.cpp` is open-drain and released
     before its output is enabled.
   - The BNO055 adapter moves into `mod_imu_bno055` as platform-neutral
     code (D-165), and `bus_idf.cpp` is deleted.
   - `mod_bus`'s `kCallToRequestUs` becomes a `bus_master` platform
     constant. The S3 keeps 33 µs. The STM32 value is estimated from the
     code path and documented as an estimate.

   Tests: native adapter tests on `fake_bus_master`, including the shared
   port-claim refusal (`bus.i2c` then `imu.bno055` on one unit names the
   owner). `test_hardware_bus.cpp`, `test_imu_modules.cpp` and
   `test_aux_link_*` stay green. `fw-s3`.
7. **H723 registration.**
   - The CMake sources and libraries, and the 8 new types: `bus.spi`,
     `bus.i2c`, `link.aux`, the three aux raw-I/O types,
     `aux_cascade_pid` and `imu.bno055`.
   - IRQ handlers at priority 6, and `H723_INPUTS` in
     `tools/validation/checks.py`.
   - The board YAML refuses SPI6, regenerated with
     `python tools/hwcaps/gen.py`. Also run `python tools/gen/gen.py` if
     the type set feeds generated outputs.
   - The RAM estimate: a layout with one `bus.spi`, two `link.aux` nodes
     and one `bus.i2c` fits.

   Tests: `fw-h723` (app and loader at zero warnings), `gen`, `native`.
8. **Aux image clock (D-167).** A Kconfig option in
   `aux_controller/targets/esp32s3/main/Kconfig.projbuild` (default
   400 kHz, range 100–400 kHz), read by `boards/devkit.hpp`, and the
   README. Tests: `aux-s3`, `aux-native`.
9. **Host bench.**
   - `inventory.py`:
     - `[boards.<h723>.harness.aux_roles]` takes distinct STM32 pins, none
       of them in `unconnected`, `roles` or `fixture_roles`;
     - an H723 main may have an aux.
   - `aux_hil_bench.py` and `aux_bus_bench.py` gain `--main h723`, with
     pins, units, endpoint and device id from the inventory:
     - SPI2 on PB13/PB15/PB14, CS0 on PB12, at 10 MHz on the 1 kHz loop;
     - I2C1 on PB9/PB8 at 400 kHz on a 100 Hz loop, or 100 kHz on a 50 Hz
       loop with the matched image;
     - the aux reset on PD10.
   - The H723 bare case adds IMU missing-sensor `InitFailed` and the
     shared port-claim refusal.
   - `docs/bench.example.toml`.

   Tests: `hil-unit` and `test_aux*bench.py`.
10. **Docs and checklists.**
    - READMEs: `bus_master`; `mod_bus` (registered by the H723);
      `mod_imu_bno055`; `mod_aux_link`; and under `platforms/stm32`, the
      top level, `gpio`, `module_adapters`, `i2c_v2`, `spi_h7` and
      `bus_master`. Also the H723 target and the S3 aux target.
    - `docs/bench.md`: "H723 main with the S3 aux (M11)", with the wiring
      table and the wired-harness approval (each run asks).
    - `plans/hardware-checklist.md`:
      - the M11 entries with Session B's pass criteria;
      - the BNO055 reads, deferred to HIL Phase D or the next physical
        BNO055 session;
      - the S3 BNO055 adapter regression, deferred to the next S3 bare
        run if the main S3 is absent.
11. **Check and hand over.**
    - Locally: `--only` the checks above, then `quick`. Read
      `build/validate/summary.json`.
    - Push. Every selected CI job must be green at zero warnings. No
      `ci:full`: no check or toolchain is added.
    - Complete the PR description with the Session B checklist unticked,
      and set the status row to `in review`.
    - Run `gh pr ready`. No merge and no bench.

## Session B (Tarun's PC) bench

The board stays unloaded, with motor and driver supply off. Hold the shared
lock. This is a wired harness (D-74): ask before every run that drives pins
and before every flash. Never write option bytes. On anything unexpected,
leave the board as it is and ask.

| Step | What | Pass |
|---|---|---|
| B0 | Check out the branch. Run `python tools/doctor.py --for all` and `python tools/validate.py quick` on Windows. Build `fw-h723`, the CLI and the aux images: `aux-spi`, stock `aux-i2c` (400 kHz), and `aux-i2c` at 100 kHz through the new Kconfig option. | `quick` green; builds at zero warnings |
| B1 | Flash the H723 app (`bench_fw.py h723`). Before wiring, with PB8/PB9/PB12–15/PD10 confirmed unconnected, run `aux_hil_bench.py --main h723 --case bare`. | Both layouts start after SAVE and reboot. `LinkDown` is the only ARM blocker. `BusOverloaded` raises at 2 kHz and clears after one second in budget. `BusFault` stays clear while idle. The IMU missing-sensor case reports `InitFailed`. SET (or SAVE) refuses `imu.bno055` on `bus.i2c`'s unit and pins with `GpioConflict`: I2C1 reaches only PB8/PB9 on the WeAct, so the runtime port claim can't be reached (design §19). The layout is restored, disarmed. |
| B2 | With power off, Tarun wires the harness below, fits 2 kΩ pull-ups from SDA and SCL to 3V3, straps aux GPIO15/16 low (0x28) and checks continuity line by line. Then move the pins from `unconnected` to `aux_roles` in the inventory. | Wiring confirmed |
| B3 | Flash COM5 with `aux-spi`. On SPI at 10 MHz on the 1 kHz loop, run `steady`, `hello`, `reset` (aux EN button), `reject`, `link-loss` and `watchdog`. | At least 10,000 clean exchanges with 0 unexpected losses and 0 overruns. `actualHz` is 10 MHz. The HELLO board id and table CRC match. Reset recovers cyclic with a new session id. The refusal reports the channel and reason. LinkLost disarms. Both aux stacks have more than 1 KiB free. |
| B4 | Flash COM5 with stock `aux-i2c`. On I2C at 400 kHz on the 100 Hz loop, run `steady`, `hello`, `reset`, `reject` and `i2c-abort`. Use the aux EN button for resets and hold it for the abort trial. Then run `steady` with the 100 kHz image on the 50 Hz loop. `sda-held` and `scl-held` are optional. | The steady criteria hold at each clock. `i2c-abort` counts aborts and recovers without a clear or reopen. |
| B5 | Read the H723 task stack marks and heap headroom with the full bus layout running. | Every task has more than 1 KiB free (the M7c baseline is at least 2,276 B), and the RAM estimate is consistent |
| B6 | Restore the H723 normal image and its saved loops-only layout, disarmed, and put COM5 on production `aux-spi`. If the main S3 is connected, run `tools/hil.py run --suite bare --only test_imu` on it; otherwise defer that check. | Restored and verified |
| B7 | Add one row per run to `plans/hardware-log.md`, and update the board state, the checklist and the inventory note. Put the numbers in the PR description. Fix what the runs found on the branch and wait for CI green again. Don't merge. | CI green; PR description complete |

Harness wiring:

| WeAct H723 | S3 aux devkit | Signal |
|---|---|---|
| PB12 | GPIO10 | SPI CS0 (GPIO) |
| PB15 | GPIO11 | SPI MOSI |
| PB13 | GPIO12 | SPI SCLK |
| PB14 | GPIO13 | SPI MISO |
| PB9 | GPIO4 | I2C SDA, 2 kΩ to 3V3 |
| PB8 | GPIO5 | I2C SCL, 2 kΩ to 3V3 |
| PD10 | EN | Aux reset, open-drain |
| GND | GND | Reference |

## Gate

CI (`--affected`): `fw-h723`, `fw-s3`, `native`, `gen`, `aux-native`,
`aux-s3` and `hil-unit`. On the bench: the aux link cyclic on both buses
with the S3 aux (B3, B4). The BNO055 reads are deferred, since no sensor
is on hand.

## Exit criteria

- **Session A:** every CI job is green, and the PR is ready with the
  Session B checklist. No hardware result is claimed.
- **Session B:** B1–B6 pass, or each blocked check is deferred with its
  pass criteria and a named phase. Fixes are on the branch with CI green
  again. The evidence paths and numbers are in the PR description.
- The PR merges only after Session B passes.
