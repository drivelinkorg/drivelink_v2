# Phase 9d — F411 on I2C, two aux on one bus

The F411 Black Pill becomes a working aux on I2C: an I2C2 slave driver of
its own for the F4's I2C v1 IP, the F411's I2C board images at 400 and
100 kHz, and `aux_hil_bench.py` taught the F411 on I2C and two aux on one
bus. It is proven on the bench with the H723 main (D-5): the F411 alone on
the H723's I2C1, then the F411 and the S3 aux side by side on that bus.
Design: [design.md](design.md) §5.6, §5.7, §6, §7. Decisions: D-1 to D-17
and D-18 to D-22 in [decisions.md](decisions.md). Agreed with the user on
2026-12-20.

## Starting

- 9c ([#331](https://github.com/drivelinkorg/drivelink_v2/pull/331)) is
  merged; read its PR description (Facts checked, Bench fixes, Handoff,
  deviations). The branch is `aux_controller-phase-9d` from `main` at
  `dc859c51`; the draft PR into `main` holds the steps; resume from its
  first unticked step.
- **Part 1 runs in a cloud session** with no hardware: it writes the code
  and runs the local checks. **Part 2 runs on the bench PC** with
  `/bench-run <pr>`. The PR stays a draft until Part 2 passes (D-9).
- Read: [workflow.md](workflow.md), the 9d section of
  [implementation.md](implementation.md) with its Notes from earlier
  phases, [aux_controller/CLAUDE.md](../../aux_controller/CLAUDE.md), the
  [common README](../../aux_controller/common/README.md) (its safety
  rules), the [runtime README](../../aux_controller/runtime/README.md),
  the [F411 target README](../../aux_controller/targets/stm32f411/README.md)
  and its `src/` (`main.cpp`, `spi_transport.*`), the S3's
  `targets/esp32s3/main/i2c_slave.*` (the model for the I2C rules: first
  byte, reload after each own transfer, release timeout, counters),
  `common/include/drivelink/aux_common/exchange_start.hpp`, the
  [STM32 platform README](../../firmware/platforms/stm32/README.md) with
  `spi_v1_slave/` (the driver, `SlaveBuffers`, its units table and its
  register-model tests in `firmware/test/native/tests/test_stm32_f4_spi_slave.cpp`
  on `stm32_f4_shim`), `gpio/` and `i2c_v2/` (the H7 master, for names
  only: the F4 IP differs), `boards/blackpill.hpp`,
  `tools/bench_fw.py` (F411 section), `tools/validation/plans.py`
  (`plan_aux_f411`), `host/test/aux_hil_bench.py` and
  `host/test/bench/inventory.py`, `docs/bench.md` (STM32F411 aux Black
  Pill, M11 with the S3 aux and with the F411 aux), the
  [drivelink-tooling skill](../../.claude/skills/drivelink-tooling/SKILL.md),
  and the `CLAUDE.md` files on the path of every file you edit.
- Safety rules (common README, D-11) and the wire don't change in this
  phase. Ask before changing one.

## Decisions taken while planning

- **D-18 F411 I2C slave.** Interrupt-driven I2C2 (event and error
  interrupts), clock stretching on (NOSTRETCH=0): it holds SCL only while
  its interrupt clears ADDR and loads the reply's first byte, or when an
  interrupt is late; zeros past the reply, never a stretch for want of
  data. At the end of every transfer addressed to it (AF after a read,
  STOPF after a write, or BERR, ARLO, OVR) the interrupt resets I2C2
  (CR1.SWRST), reconfigures it and preloads the newest committed reply, so
  each reply starts at its first byte whatever the last transfer did (the
  S3's rule, design §5.7). Another aux's transfers never reset it.
- **D-19 Bus release.** The F411 I2C has no hardware timeout: the
  transport checks at every link-task wake (1 kHz poll) and, when I2C2 has
  been BUSY with no byte progress or SCL has read low for 20 ms (the S3's
  `kReleaseUs`), resets I2C2, which releases SDA, and counts
  `bus_release`.
- **D-20 I2C clock.** Build-time images, as the S3's `i2c_100khz`: the
  F411 CMake picks the link (SPI, I2C at 400 kHz, I2C at 100 kHz) with a
  cache variable; `aux-f411` builds all three and the `hang` image;
  `bench_fw.py f411` takes the image to flash. The boot line reports the
  clock the image assumes.
- **D-21 Bench set.** Part 2 runs the roadmap's set only: on the F411
  alone over I2C at 400 and 100 kHz `steady`, `sda-held`, `sda-release`,
  `scl-held`, `i2c-abort`, the straps (0x30–0x33), then two aux on one
  bus. Deferred to Phase 12: I2C `hello`, `reset`, `watchdog`,
  `link-loss` and the disarmed `closed-loop` on the F411, the malformed
  peer reply at each strap (as for the S3), and a captured mid-reply cut.
- **D-22 Two aux on the bench.** `[boards.aux]` keeps `board = "f411"`
  and gains `peer_console` (the S3 aux's COM5) and `peer_node` (0x28),
  read only by a new `pair` case. The S3 has no reset line there (PD10
  drives the F411's NRST): its EN button. A partial read is shown by
  holding one aux in reset across a few transfers, then tapping SDA to GND
  during traffic; a captured mid-reply cut waits for Phase 12's fixture.

## Part 1 — code (cloud session)

Each step lists its tests. Commit at the end of each step; push at the end
of a step or when stopping. Name the commits `aux_controller 9d: <what>`.

0. **Facts.** Check against DS10314, RM0383, AN2606 and the F411 errata
   sheet ES0287, and record each in the PR's "Facts checked" with its
   source and section:
   - I2C2's AFs: PB10 AF4 `I2C2_SCL`, PB3 AF9 `I2C2_SDA` (the board file
     and hwcaps table already say so; 9c checked them in ST's open pin
     data), I2C2 on APB1 (48 MHz here), its RCC enable and reset bits,
     `I2C2_EV_IRQn` and `I2C2_ER_IRQn`;
   - the F411 has no Fast-mode Plus I2C (FMPI2C1 is on the F410/F412/F413,
     not the F411): 400 kHz is the most;
   - the slave's CR2.FREQ rule for Fast mode (at least 4 MHz) and the
     FLTR register's analog and digital filters (ANOFF, DNF), which the
     driver sets;
   - RM0383's slave sequences: ADDR cleared by reading SR1 then SR2, TRA,
     the slave transmitter's end on AF (STOPF is not set after a NACK),
     STOPF cleared by reading SR1 then writing CR1, BTF with NOSTRETCH=0,
     the interrupt sources under ITEVTEN, ITBUFEN and ITERREN, and the
     SWRST procedure;
   - ES0287's I2C errata and the workaround each needs in slave mode (D-18
     keeps NOSTRETCH=0 for the "data valid time violated without OVR"
     item);
   - PB3 is JTDO in AF0 at reset with no pull (9c read `GPIOB_PUPDR`
     reset `0x00000100`), so switching it to AF9 only gives up the JTAG
     TDO the bench doesn't use;
   - AN2606: I2C2 on PB10/PB3 at 0x39 (7-bit) for the F411 (9c checked
     it in Part 2); the straps never reach 0x39 (D-14).
   Network access to st.com may be blocked in the cloud: use what can be
   reached (`vendor/stm32_open_pin_data`, `vendor/cmsis_device_f4`), and
   list what could not be checked, with the value the code assumes, so
   Part 2 checks it in B0.
1. **I2C2 slave.** A driver of its own in
   `firmware/platforms/stm32/i2c_v1_slave/` (the F4 I2C IP, also on
   F1/F2/L1; name it to fit), free of `aux_common`, D-18:
   - Static buffers given by the caller: an RX buffer of the link's
     longest request and two TX buffers of the longest reply, TX zeros
     past the reply. Reuse `stm32_spi_slave::SlaveBuffers` and `fillTx`
     for the TX ownership where they fit (moved to a shared place both
     drivers link if so) rather than copy them; the `dup` check decides
     what counts as a copy.
   - Configured: own address (7-bit, from the board's node id), ACK on,
     NOSTRETCH=0, general call off, FREQ = the APB1 clock in MHz, the
     filters from step 0, pins open-drain AF with no pull (the board's
     2 kΩ pull-ups), priorities at or below
     `configMAX_SYSCALL_INTERRUPT_PRIORITY`.
   - Write phase: the first RXNE of a transfer takes the TIM5 µs
     timestamp (`first_byte_us`); every byte goes into the RX buffer,
     overflow counted.
   - Read phase: ADDR with TRA=1 takes `match_us`, hands the request (its
     bytes, `first_byte_us`, `match_us`) to the task with
     `Wake::fromIsr`, picks the newest committed TX buffer, and loads its
     first byte; TXE/BTF feed the rest, then zeros.
   - End (AF, STOPF, BERR, ARLO, OVR on a transfer addressed to it): count
     a read that sent fewer bytes than the reply (`partial`), reset
     I2C2 through CR1.SWRST, reconfigure, and arm with the newest reply.
   - The stuck-bus check (D-19) as a task-side call with the time passed
     in: BUSY with no byte interrupt, or SCL low, for 20 ms resets I2C2
     and counts `bus_release`.
   - Counters for the `aux driver:` line, in this order: `requests`,
     `partial`, `rx_overflow`, `bus_release`, `berr`, `arlo`, `ovr`,
     `resets`, plus the transport's in step 2; README with the timing,
     the reset rule and the counters.
   - No allocation, logging or blocking in an interrupt or per exchange.
   Tests: native register-model tests on `stm32_f4_shim` grown with I2C v1
   (as 9c grew it with SPI, DMA and EXTI): the configured registers; a
   write then read exchange hands the request with both timestamps and
   sends the reply then zeros; ADDR clears in the documented order; a
   partial read (AF early) resets through SWRST and the next read starts
   at the new reply's first byte; a write-only transfer (STOPF) resets
   and keeps the reply; BERR/ARLO/OVR counted and recovered; a reply
   committed between exchanges goes out next; the 20 ms release (and no
   release at 19 ms or with bytes still moving); another address's
   traffic touches nothing.
2. **F411 I2C transport and images.** `aux_controller/targets/stm32f411/src/i2c_transport.*`
   implements the runtime's `Transport` over the driver (as
   `spi_transport.*`): `service()` takes the handed request, computes the
   start with `aux_common::i2cExchangeStart()` and the board's clock,
   counts `start_fallback` when it falls back, calls
   `LinkSlave::onTransfer()`, loads the next reply, and runs the stuck-bus
   check; `replyChanged()` commits the rebuilt reply. `main.cpp` picks the
   board and transport from the link the image is built for (D-20): a
   CMake cache variable (`DRIVELINK_F411_LINK`: `spi`, `i2c`,
   `i2c_100khz`; name it to fit) sets `blackpillI2c(400000)` or
   `blackpillI2c(100000)`; the identity's frame limits are what the I2C
   buffers hold; the boot line names the transport, node id, straps and
   the I2C clock. The I2C vectors (`I2C2_EV_IRQHandler`,
   `I2C2_ER_IRQHandler`) live in the transport file as the SPI's do; the
   SPI image keeps its vectors and behaviour. The straps are read once at
   boot (9c's `F411BoardIo`). Tests: the F411 build of each image with
   zero warnings (`aux-f411`); the image-to-board mapping natively, if it
   is pure.
3. **Build and checks.** `plan_aux_f411` builds the SPI, I2C (400 kHz),
   I2C (100 kHz) and `hang` images (separate build folders);
   `bench_fw.py f411` gains the image choice (default SPI, as today), with
   its cache check refusing a build folder configured for another link;
   `native` gains the new driver's tests; the `aux-f411` description
   names the images. Use the drivelink-tooling skill. Run
   `python tools/validate.py --only dup` and remove or accept what it
   reports. Tests: the validation tool's tests and `bench_fw.py`'s tests
   (the image option, the cache check).
4. **Bench script.** `host/test/aux_hil_bench.py` and
   `host/test/bench/inventory.py`:
   - The F411 runs I2C cases: node 0x30 by default (`--node` for the
     straps), the F411's wiring (PB10 SCL, PB3 SDA, NRST) in prompts and
     reports, `i2c-abort` asks for the F411's NRST button, `--i2c-hz
     100000` requires the F411's boot line to report 100 kHz, `steady` on
     I2C fails if `partial`, `rx_overflow`, `bus_release`, `berr`, `arlo`,
     `ovr` or `start_fallback` grow (as `f411_counters_clean` does for SPI).
   - `peer`: the absent address is generalised (today 0x28/0x29) and the
     malformed-reply part can be skipped (deferred, D-21), so the straps
     run as `peer` at each of 0x30–0x33.
   - `[boards.aux]` gains `peer_console` and `peer_node` (D-22).
   - A `pair` case (I2C only, H723 main, F411 aux with a peer): two
     `link.aux` nodes on the one `bus.i2c` (the F411 at its node with
     PD10 as reset, the S3 at `peer_node` with none), each with a servo
     on its own unwired pin; then in order:
     1. both cyclic for 10,000 exchanges each at 400 kHz / 100 Hz: no
        lost cycles on either node, no `BusOverloaded`, H723 overruns 0,
        both consoles' driver counters clean;
     2. the bus budget: the report records both nodes' packed estimates
        and the bus's measured exchange times, and their sum fits half
        the loop period;
     3. exchange starts: `start_fallback` does not grow on either aux,
        and each node's reply age stays within one loop period (the
        second address's exchange starts later than the first);
     4. stuck bus with both on it: SDA held, then SCL held (operator
        prompts as `sda-held`/`scl-held`); `BusRecovered`, both nodes
        back to cyclic;
     5. partial read (D-22): hold the F411's NRST across a few transfers
        (the S3 node loses no cycles), then the S3's EN (the F411 node
        loses none), then tap SDA to GND during traffic; both back to
        clean cyclic with no CRC errors after the window, the F411's
        `partial` grown.
   - `docs/bench.example.toml` shows the new keys.
   Tests: the script's and the inventory's unit tests (F411 I2C allowed
   and its node default, the 100 kHz boot-line check, the I2C counters
   check, `peer`'s generalised address and skippable malformed part,
   the peer keys, the `pair` layout of two nodes and its checks on
   recorded samples).
5. **Docs.** `docs/bench.md`: an M11 subsection for the F411 on I2C (the
   wiring table below, flashing each image, the commands of Part 2, the
   straps, the driver line's counters) and one for two aux on one bus;
   the F411 target README (I2C images, rules, counters), the platform
   README's driver list, `aux_controller/CLAUDE.md`'s F411 line (SPI2 and
   I2C2), design §5.7 if the driver differs from D-18/D-19, and the
   deferred checks of D-21 in `plans/hardware-checklist.md` with Phase 12
   named. Tests: none beyond the checks.

## Gate

The affected set (no `ci:full`): `gen`, `native`, `aux-native`,
`aux-f411`, `hil-unit`, `dup` and what else it selects (a change under
`tools/validation/` selects every check in CI). Name in the PR what ran
locally and what is left to CI. `aux-f411` once locally on Windows in
Part 2 (B0), since its build plan changes.

## Part 2 — bench (`/bench-run <pr>` on the bench PC)

The WeAct H723 (`COM10`) is the main with its M11 harness; the F411 Black
Pill (`COM13`) is the aux, on its SPI wires from 9c plus I2C; the S3 aux
(`COM5`) stays on its I2C wires (PB8/PB9 with the 2 kΩ pull-ups) on its
stock 400 kHz I2C image at 0x28. Unloaded board, motor and driver supply
off, shared lock held. Ask before each rewiring, each flash and each run
that drives pins.

- **B0. Build and flash.** `python tools/validate.py --only aux-f411` on
  Windows. With the H723 on a layout without `link.aux` (its aux buses
  idle), flash the F411's I2C 400 kHz image with `bench_fw.py f411`. The
  CDC console shows the boot line with `transport=i2c`, node 0x30 and
  the 400 kHz clock, and `aux link:` lines with no good cycles; every
  task above 1 KiB free. Check the facts step 0 could not reach.
- **B1. Wiring.** Power off, with approval: F411 PB10 to the H723 PB8
  (SCL) line and PB3 to the PB9 (SDA) line, beside the S3 (the S3 stays
  powered whenever it is wired, since an unpowered S3 clamps the lines),
  GND common; PB0 and PB1 open (0x30). Check continuity and no shorts.
  `aux_hil_bench.py --main h723 --case bare`.

  | WeAct H723 | F411 Black Pill | Signal |
  |---|---|---|
  | PB8 | PB10 | I2C SCL (2 kΩ to 3V3, shared with S3 GPIO5) |
  | PB9 | PB3 | I2C SDA (2 kΩ to 3V3, shared with S3 GPIO4) |
  | PD10 | NRST | Aux reset, open-drain (from 9c) |
  | GND | GND | Reference |

- **B2. F411 alone at 400 kHz / 100 Hz** (the S3 idle on the bus, not
  configured on the main): `steady` (10,000 exchanges; the I2C driver
  counters clean, H723 overruns 0), `sda-held`, `sda-release`,
  `scl-held`, `i2c-abort` (the F411's NRST held across a few transfers),
  with the Phase 7 criteria (bounded clears, `BusRecovered`, reopen,
  return to cyclic, no `BusFault` left).
- **B3. F411 alone at 100 kHz / 50 Hz:** flash the I2C 100 kHz image
  (the main's aux buses idle), then `steady` and the four recovery cases
  with `--i2c-hz 100000`; then reflash the 400 kHz image.
- **B4. Straps at 400 kHz:** with power off between settings, PB0 and
  PB1 to 3V3 through jumpers for 0x31, 0x32, 0x33, then open again; at
  each, `peer --node <addr>` without the malformed part: HELLO's node id,
  absent-address aborts, zero healthy-node losses, zero reopens, steady
  cyclic after.
- **B5. Two aux on one bus at 400 kHz / 100 Hz:** `pair` with the S3 at
  0x28 and the F411 at 0x30 (sub-checks 1–5 of step 4), both consoles
  captured.
- **Deferred** (hardware checklist, Phase 12, D-21): I2C `hello`,
  `reset`, `watchdog`, `link-loss` and the disarmed `closed-loop` on the
  F411; the malformed peer reply at each F411 strap; a captured mid-reply
  cut on the shared bus.
- One short row per run in the [hardware log](../hardware-log.md), the
  numbers in the PR, the [board state](../hardware-checklist.md#board-state)
  updated: the F411 left on this branch's I2C 400 kHz image with both its
  SPI and I2C wires, the S3 aux on its I2C image and wires, the H723
  restored to its normal layout, disarmed.

## Exit criteria

- The F411 runs the aux link over I2C2 on the shared runtime with D-18's
  reset rule and D-19's release, and its SPI image is unchanged.
- The I2C driver's register sequence passes on the register model, with
  the partial-read, write-only, error and release cases; the reused
  buffer logic keeps its tests.
- `aux-f411` builds the SPI, I2C 400 kHz, I2C 100 kHz and hang images
  with zero warnings; `bench_fw.py f411` flashes any of them.
- B0–B5 pass on the bench; the deferred checks are in the checklist with
  Phase 12 named.
- design.md §5.7 states D-18 and D-19.

## Size and ratings

About 2800 changed lines (generated outputs excluded): the I2C slave and
its register-model tests ~1100, the F411 transport and image selection
~300, build, `bench_fw.py` and validation ~250, the bench script and
inventory with tests ~700, docs ~450. D 8, I 7.
