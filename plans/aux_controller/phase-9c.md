# Phase 9c — F411 on SPI

The F411 Black Pill becomes a working aux on SPI: board data for an SPI
and an I2C build, the runtime's STM32 adapters, the seam `Hal` over the
STM32 `module_adapters`, an SPI2 slave driver of its own for the F4's SPI
IP, and HELLO identity. It is proven on the bench with the H723 main (D-5)
over the M11 harness. The I2C slave and two aux on one bus are Phase 9d.
Design: [design.md](design.md) §5.5, §5.7, §6, §7, §11. Decisions: D-1 to
D-11 and D-12 to D-16 in [decisions.md](decisions.md). Agreed with the
user on 2026-12-20.

## Starting

- 9a ([#312](https://github.com/drivelinkorg/drivelink_v2/pull/312)) and
  9b ([#313](https://github.com/drivelinkorg/drivelink_v2/pull/313)) are
  merged; read their PR descriptions (Handoff, Facts checked, deviations).
  The branch is `aux_controller-phase-9c` from `main` at `15eb471d`; the
  draft PR into `main` holds the steps; resume from its first unticked
  step.
- **Part 1 runs in a cloud session** with no hardware: it writes the code
  and runs the local checks. **Part 2 runs on the bench PC** with
  `/bench-run <pr>`. The PR stays a draft until Part 2 passes (D-9).
- Read: [workflow.md](workflow.md), the 9c section of
  [implementation.md](implementation.md) with its Notes from earlier
  phases, [aux_controller/CLAUDE.md](../../aux_controller/CLAUDE.md), the
  [common README](../../aux_controller/common/README.md) (its safety
  rules), the [runtime README](../../aux_controller/runtime/README.md),
  the [F411 target README](../../aux_controller/targets/stm32f411/README.md),
  the [S3 target README](../../aux_controller/targets/esp32s3/README.md)
  and its `main/` sources (the model for wiring a target), the
  [STM32 platform README](../../firmware/platforms/stm32/README.md) with
  `gpio/`, `tim/`, `iwdg/`, `usb/`, `core_os/`, `module_adapters/` and
  `spi_h7/` (the register-model test pattern), the
  [hwcaps README](../../hwcaps/README.md), `host/test/aux_hil_bench.py`
  and `host/test/bench/inventory.py`, `docs/bench.md` (STM32F411 aux Black
  Pill, M11), the
  [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md)
  (step 7), and the `CLAUDE.md` files on the path of every file you edit.
- Safety rules (common README, D-11) don't change in this phase. Ask before
  changing one, or the wire.

## Decisions taken while planning

- **D-12 Bench wiring.** The H723's SPI2 harness (PB12–PB15) and its PD10
  reset line move from the S3 aux to the F411 (NRST); the S3 keeps its I2C
  wires for 9d. The aux motor roles (H723 PD0, PD1, PE7, PE8) move to the
  F411's PA6 (PWM, TIM3 CH1), PA5 (DIR), PB6/PB7 (encoder A/B, TIM4
  CH1/CH2).
- **D-13 Session id.** No RNG on the F411: a hash of ADC noise (the
  temperature sensor and VREFINT, several conversions' low bits), the
  TIM5 count at clock and USB start-up and the UID, fed to
  `aux_common::nextSessionId()` with the last boot's id kept in a
  magic-checked `.noinit` word (it survives NRST, IWDG and software resets,
  as the S3's `RTC_NOINIT`).
- **D-14 Board pins.** Driver enable on PA10 (high enables; needs a board
  pull-down). The I2C build's address is 0x30 plus straps PB0 (+1) and PB1
  (+2): 0x30–0x33, clear of the S3's 0x28–0x2B and the ROM bootloader's
  0x39. Both builds reserve PA10, PB0 and PB1.
- **D-15 NSS edges.** The rising NSS edge (exchange end) resets the SPI:
  SPI2 and both DMA streams disabled, SPI2 reset through RCC, the received
  length taken from the RX stream's NDTR, the buffers swapped and the SPI
  re-armed with the latest prepared reply. The falling edge only records
  the exchange start. A frame that starts before the re-arm finished is
  counted (`not_armed`) and is a lost cycle. The master clocks one SCK
  period after CS, so a reset at the falling edge would lose the frame.
  design.md §5.7 says so from this phase.
- **D-16 Bench set.** Part 2 runs the checks the F411 adds: `bare`,
  `steady`, `hello`, `reset`, `watchdog`, `link-loss` and the disarmed
  `closed-loop` (4096 B) over SPI, and the console's stats. `reject` and
  `request-cut` on the F411 are deferred to Phase 12 (their rules are the
  main's and aux_common's, proven with the S3 aux); `closed-loop` at
  3072 B is a main-stack check already run in 9b.

## Part 1 — code (cloud session)

Each step lists its tests. Commit at the end of each step; push at the end
of a step or when stopping. Name the commits `aux_controller 9c: <what>`.

0. **Facts.** Check against DS10314, RM0383 and AN2606 (STM32F411xx), and
   record each in the PR's "Facts checked" with its source and section:
   - SPI2's AF5 on PB12 (NSS), PB13 (SCK), PB14 (MISO), PB15 (MOSI) (the
     hwcaps table, from ST's open pin data, already says so) and SPI2 on
     APB1 (48 MHz here);
   - the SPI slave's maximum SCK at fPCLK1 = 48 MHz and the slave output
     timing (tv(SO), th(SO)) against 10 MHz;
   - SPI2's DMA requests: DMA1 stream 3 channel 0 (RX) and stream 4
     channel 0 (TX) (RM0383 DMA1 request mapping), and the F4 SPI's
     slave start-up rules (DR loaded before the first SCK, the order of
     SPE and the DMA enables, clearing OVR, the RCC reset);
   - NSS as an EXTI input while PB12 is in AF mode (the input stage stays
     on), EXTI line 12 on `EXTI15_10_IRQn`;
   - AN2606: SPI2 and I2C2 among the F411's ROM bootloader interfaces with
     these pins, its I2C address (0x39), and whether SPI2 or I2C2 traffic
     while the F411 sits in ROM DFU can make the bootloader pick that bus
     instead of USB (the implementation.md note); write the result into
     `docs/bench.md`'s F411 section in step 8 (keep the main's aux buses
     idle while flashing the F411 either way);
   - RM0383: the JTAG/SWD pins' pulls at reset (PA15 and PB4 up, PA13 up,
     PA14 down, PB3 floating in AF0) and the reset mode of every other pin
     (input floating on the F4, where the H723 starts in analog), which
     `releasePin`'s analog mode (D-11) must match in effect;
   - the TIM5 CH4 / ADC temperature-sensor and VREFINT channels and the
     sampling time D-13's noise source needs.
   Network access to st.com may be blocked in the cloud: use what can be
   reached, and list what could not be checked so Part 2 checks it.
1. **Board data.** `hwcaps/defs/boards/weact_blackpill_f411_aux_spi.yaml`
   and `..._aux_i2c.yaml` (MCU `stm32f411ceux`), board ids 5 and 6 in
   `hwcaps/defs/registry.yaml` (append only). Reserved in both: PH0/PH1
   (HSE), PC14/PC15 (LSE), PA11/PA12 (USB), PA13/PA14 (SWD), PC13 (LED),
   PA0 (KEY), PB2 (BOOT1), PA10 (DRIVER_EN), PB0/PB1 (address straps), the
   other build's bus pins; `link_only`: SPI2's four pins in the SPI build,
   PB10/PB3 in the I2C build; `unsafe_at_reset`: PA15 and PB4 (pulled up at
   reset), and any other pin step 0 finds pulled at reset; `reserved_units`:
   TIM5 (system timer), SPI2 or I2C2 (the link). Run
   `python tools/hwcaps/gen.py` and commit its outputs (`docs/boards/`
   included). Tests: the hwcaps generator's tests and `gen --check`; a
   hwcaps native test that both boards load and that every board pin the
   F411 pin table offers excludes the reserved and link pins.
2. **Board files.** `aux_controller/targets/stm32f411/include/aux_f411/f411_board.hpp`
   (`F411Board`: the common `Board` plus the SPI's pins and mode, and the
   I2C's pins, port and assumed clock for 9d) and `boards/blackpill.hpp`
   with `blackpillSpi()` (node id 0, no straps, SPI mode 0) and
   `blackpillI2c()` (0x30 + PB0/PB1, D-14), both with the driver enable on
   PA10, `max_channels` the link's maximum and `Limits` from what the
   STM32 TIM driver serves (motor PWM range, servo 50..333 Hz, the encoder
   filter's longest glitch, closed-loop control 125..1000 Hz; check them
   against `tim/`'s `tim_math` and its README). Pure headers, built
   natively. Tests: `test_f411_target.cpp` gains the board cases (as
   `test_s3_target.cpp`): `checkBoard()` passes for both, the node ids for
   each strap combination (0x30–0x33, never 0x39), the transport pins are
   the board table's `link_only` pins, the hwcaps board's transport
   matches.
3. **Runtime on STM32.** `aux_controller/runtime/stm32/` with
   `port_impl.hpp` (`DRIVELINK_AUX_ISR` empty; `CriticalSection` over
   `taskENTER_CRITICAL()` / `taskENTER_CRITICAL_FROM_ISR()`, keeping the
   saved mask for the exit; `yieldFromIsr` with `portYIELD_FROM_ISR`) and
   the task-context adapters: `Stm32WakeTimer` (`rtos_util::TaskTimer` on
   TIM5, periodic and one-shot), `IwdgTaskWatchdog` (the link task feeds
   the IWDG once `add()` has run; before `add()` and after `remove()` the
   console task feeds it, so a link that never starts doesn't reset-loop
   the board), `CdcLineSink` (the USB CDC console, see step 5) and
   `Stm32RunnerLog` (to the console, start-up only). `runtime/CMakeLists.txt`
   gains a non-IDF target build (the tasks and the STM32 adapters, on the
   target's FreeRTOS, `rtos_util` and `core_os`) beside the native pure
   library; the shared runtime sources don't change (the 9b exit
   criterion), except where an include needs the STM32 `core_os`'s
   `freertos/` shim. The runtime README's adapter table gains the STM32
   column. Tests: the F411 build (step 6); the adapters' pure parts, if
   any (the watchdog hand-over), natively.
4. **SPI2 slave.** A driver of its own in
   `firmware/platforms/stm32/spi_v1_slave/` (the F4 SPI IP, also on F1/F2/L1;
   name it to fit), D-15:
   - Static buffers: two TX and two RX of the link's largest
     `PreparedReply::rx_capacity` (a multiple of 4), TX zero-filled past
     the reply.
   - Armed state: SPI2 slave, 8-bit, mode from the board, hardware NSS,
     RX on DMA1 stream 3 and TX on stream 4 (from step 0), both
     `rx_capacity` long, TX's first byte in DR before NSS can fall.
   - NSS falling (EXTI12, both edges): the TIM5 µs timestamp into the
     exchange-start record (the shared `aux_common` NSS edge ring, as the
     S3 uses).
   - NSS rising: the sequence of D-15, the finished RX buffer and its
     length handed to the task (`Wake::fromIsr`), the next armed with the
     newest prepared TX buffer; a frame the task hasn't taken yet is
     replaced and counted (`rx_overrun`).
   - The link task (`service()`): hands the finished frame to
     `LinkSlave::onTransfer()` with its start, writes the next reply into
     the TX buffer not in flight and marks it ready; `replyChanged()` does
     the same between exchanges (the watchdog latch shows at the next
     exchange, with no `stale_reply` as on the S3).
   - The ownership of the buffers (in flight, ready, being written, RX
     handed over) is a pure class with native tests; the register sequence
     runs on the F4 register model (`firmware/test/native/tests/stm32_f4_shim`,
     grown with SPI, DMA and EXTI as `stm32_spi_shim` models the H7 SPI).
   - Interrupt priorities at or below `configMAX_SYSCALL_INTERRUPT_PRIORITY`
     (they call FreeRTOS); no allocation, logging or blocking in an
     interrupt or per exchange.
   - Counters for the `aux driver:` line: `transfers`, `nss_falls`,
     `not_armed`, `rx_overrun`, `dma_err`, `spi_err` (OVR/MODF), in this
     order; README with the timing and the counters.
   - Implements the runtime's `Transport` in the F411 target (or a thin
     adapter there), so the platform driver stays free of `aux_common`.
   Tests: native register-model tests (the armed registers and order, a
   rise re-arms with the newest TX buffer and resets SPI2 through RCC, NDTR
   to length, a fall without a re-arm counts `not_armed`, DMA and OVR
   errors counted and recovered, the rx-capacity zero-fill, an unread frame
   replaced); the pure buffer-ownership tests.
5. **F411 aux app.** `aux_controller/targets/stm32f411/src/`: `main.cpp`
   wires the runtime as the S3's `app_main.cpp` does (board, `SeamHal` over
   an `F411BoardIo`, `LinkSlave`, the SPI transport, `LinkRunner`,
   `StatsTask`), after `stm32_module_adapters::setMcu()` and
   `stm32_tim::reserve(5)`:
   - `F411BoardIo`: the driver enable (PA10, driven low at boot), the
     straps (PB0/PB1 read once with pull-downs off, then released), and
     `releasePin` = analog (D-11), the refused-open log line.
   - Identity (D-13): version and the first four bytes of the ELF build id,
     `McuKind::Stm32f411`, the 12-byte UID, the session id; SPI frame
     limits = the link's ceilings. The pure part of the session id (the
     noise mix) in `include/aux_f411/` with native tests.
   - The console: the identity line on each USB connection and DTR rise
     (as 9a), the boot line (board, transport, node id, straps, session,
     version), and the runtime's `aux link:` / `aux driver:` /
     `aux control:` lines every 5 s through one writer, so the stats task
     and the console task never write the CDC at once. The 9a heartbeat
     stays.
   - The link task's stack, priority and poll rate (1 kHz, the TIM5 timer
     service's 500 µs floor allows it) as constants with the reasons;
     every task's stack above 1 KiB free in the stats.
   - The image links `tim/` and `module_adapters/` now; the target and
     platform READMEs say so (pins, the link, the console lines, the
     rules: outputs off until commanded, a hung link task resets through
     the IWDG within about 1 s).
   Tests: the F411 build with zero warnings (`aux-f411`), the session-id
   mix and board-io's pure parts natively.
6. **Build and checks.** The F411 CMake builds the SPI board image (the
   `hang` image stays); the I2C board image comes in 9d. Use the
   drivelink-tooling skill: `aux-f411`'s inputs in
   `tools/validation/checks.py` gain `aux_controller/common`,
   `aux_controller/runtime` and the seam headers; `native` gains the new
   driver's tests. Run `python tools/validate.py --only dup` and remove or
   accept what it reports. Tests: the validation tool's tests.
7. **Bench script for the F411.** `host/test/aux_hil_bench.py` and
   `host/test/bench/inventory.py`: `[boards.aux]` gains `board = "<name>"`
   naming the inventory's F411 entry (its CDC console; `kind` decides the
   aux), default the S3 as today. With an F411 aux the script uses its
   wiring (SPI2 PB12–PB15, NRST) and motor pins (PA6, PA5, PB6, PB7) in
   prompts and reports, refuses I2C cases until 9d, and reopens the CDC
   console after a reset (the port drops and re-enumerates; the S3's
   UART bridge doesn't). `docs/bench.example.toml` shows it. Tests: the
   script's and the inventory's unit tests (the F411 aux selection, I2C
   refused, the console reopen, the report's wiring and motor pins).
8. **Docs.** `docs/bench.md`: the F411 section (flashing with the main's
   aux buses idle, the step 0 AN2606 result) and an M11 subsection for the
   F411 aux (the wiring table of D-12 with GND, the motor-role table, the
   commands of Part 2, the console lines); `docs/development.md` if the
   build commands change; `aux_controller/CLAUDE.md`'s F411 line (no
   longer a skeleton). Tests: none beyond the checks.

## Gate

The affected set (no `ci:full`): `gen`, `native`, `aux-native`, `aux-f411`,
`aux-s3` (runtime CMake), `hil-unit`, `dup` and what else it selects. Name
in the PR what ran locally and what is left to CI. `aux-f411` once locally
on Windows in Part 2 (the bench PC builds the image anyway).

## Part 2 — bench (`/bench-run <pr>` on the bench PC)

The WeAct H723 (`COM10`) is the main with its M11 harness; the F411 Black
Pill (`COM13`) is the aux; the S3 aux stays wired on I2C only. Unloaded
board, motor and driver supply off, shared lock held. Ask before each
rewiring, each flash and each run that drives pins.

- **B0. Build and flash.** `python tools/validate.py --only aux-f411` on
  Windows. With the H723 on a layout without `link.aux` (its aux buses
  idle), `python tools/bench_fw.py f411`. The CDC console shows the
  identity and boot lines and, with no main, `aux link:` lines with no
  good cycles; every task above 1 KiB free. Check the facts step 0 could
  not reach.
- **B1. Bare and wiring.** `aux_hil_bench.py --main h723 --case bare`
  (main-only, as M11). Then, power off and with approval, move SPI2 and
  PD10 from the S3 to the F411 (D-12; PB12→PB12 NSS, PB13→PB13 SCK,
  PB14←PB14 MISO, PB15→PB15 MOSI, PD10→NRST, GND), check continuity and
  no shorts, and declare `[boards.aux] board = "f411"`.
- **B2. SPI raw I/O.** With `--main h723 --transport spi`: `steady`
  (10 MHz / 1 kHz, 10,000 exchanges: `crc=0`, `not_armed=0`,
  `rx_overrun=0`, `dma_err=0`, `spi_err=0`, no trips), `hello` (the
  F411's identity: version, build id, UID, `McuKind` F411, a new session
  id), `reset` (NRST button, the session restarts, the console reopens),
  `watchdog` and `link-loss` (the Phase 7 criteria: outputs safe within
  the effective timeout, the latch until a newer arm generation).
- **B3. Closed loop, disarmed.** Move the motor roles (power off, with
  approval) to F411 PA6/PA5/PB6/PB7 with 10 kΩ pull-downs to GND on the
  four lines (the board pull-downs design §6.2 asks for; the Black Pill
  has none), then `closed-loop --stack-bytes 4096` on SPI against the
  [Phase 8c disarmed criteria](../hardware-checklist.md#closed-loop-disarmed-follow-up-phase-8c);
  the meter reads the four lines low after the channels close.
- **Deferred** (hardware checklist, Phase 12): `reject` and `request-cut`
  on the F411; `motor` (no motor on hand) stays deferred as in 9b.
- One short row per run in the [hardware log](../hardware-log.md), the
  numbers in the PR, the [board state](../hardware-checklist.md#board-state)
  updated: the F411 left on this branch's SPI aux image, the S3 aux on its
  I2C wires, the H723 restored to its normal layout, disarmed.

## Exit criteria

- The F411 runs the aux link over SPI2 on the shared runtime and seam
  `Hal`, with the STM32 adapters beside `runtime/idf/` and no change to
  the shared runtime's behaviour.
- The F411 board data, board files, SPI slave buffer logic and session-id
  mix have native tests; the SPI driver's register sequence passes on the
  register model.
- B0–B3 pass on the bench; the deferred checks are in the checklist with
  Phase 12 named.
- design.md §5.7 states the NSS rule of D-15.

## Size and ratings

About 3000 changed lines (generated outputs excluded): the SPI slave and
its tests ~900, the F411 app ~450, the STM32 runtime adapters ~350, board
data and files with tests ~350, the bench script and inventory ~400, docs
~300. D 8, I 8.
