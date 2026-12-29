# SIM13 — Hardware rules for the STM32 drivers

[Roadmap](roadmap.md#sim13--hardware-rules-for-the-stm32-drivers) · Design [§9](design.md#9-architecture), [§10](design.md#10-fault-catalog) ·
Decisions D-37, D-69 to D-71 · [Fault probes of the audit](audit-simulation.md#fault-probes).

The register models of the STM32 driver tests learn the hardware's rules of order and waiting. A driver that breaks one fails
its test. The files that join tested drivers to the modules are compiled and run. No firmware source changes, and no board takes part.

**Size:** about 3,000 changed lines (*estimate*), one PR.

## Checked against the manuals

RM0468 Rev 3, RM0383 Rev 4, ES0491 Rev 9 and ES0287 Rev 6, from st.com on 2026-12-29.

| Fact | Source |
|---|---|
| SPI: CFG1 (but for RXDMAEN and TXDMAEN) and CFG2 are write protected while SPE=1. TSIZE changes only with the SPI disabled | RM0468 §55.11.1 to §55.11.4 |
| SPI with DMA starts in the order RXDMAEN, streams, TXDMAEN, SPE, and closes in the order streams, SPE, RXDMAEN and TXDMAEN | RM0468 §55.4.14 |
| I2C: a software reset is "PE=0, check PE=0, PE=1", at least 3 APB cycles. TIMINGR, ANFOFF and DNF change only with PE=0 | RM0468 §52.4.6, §52.7.1, §52.7.5 |
| I2C: address, direction, NBYTES and the like don't change while START is set. TXDR is written only with TXE=1 | RM0468 §52.7.2, §52.7.11 |
| DMA: a stream's setup is written only with EN=0, and its flags are cleared before EN=1 | RM0468 §15.5.5, §15.5.6 |
| TIM: CCxS is writable only with CCxE=0. UG loads the preloaded registers before the counter starts. An encoder counts each valid edge while CEN=1 | RM0468, chapters TIM1/TIM8 and TIM2 to TIM5 |
| A register access with the unit's bus clock off isn't supported | RM0468, RCC chapter |

**Two findings:**

- **PR-2 may be harmless.** The probe removed three reads of CR1, but the read of `CR1 | PE` stays between PE=0 and PE=1, which is all that
  §52.4.6 asks for. The catalog gets a fault that leaves no read there (D-71).
- **The H723 SPI driver breaks both orders of §55.4.14.** It enables the RX stream before RXDMAEN, and after a DMA error it clears SPE before it stops the
  streams. Its bench runs passed. The two rules stay off until a separate change has fixed the driver and checked it on the bench (D-70).

## Steps

1. **One H723 register model.** `firmware/test/native/tests/stm32_h7_model/` replaces `stm32_spi_shim`, `stm32_i2c_shim`, `stm32_tim_shim` and
   `stm32_usart_shim`: one device header with GPIO, RCC, SYSCFG, SPI, DMA, DMAMUX, I2C, TIM and USART. `stm32_timer_shim` (TIM5 with FreeRTOS) stays.
   - A list of breaches (`rule`, manual section, what happened) that each fixture checks when it ends.
   - The bus and line models stay in their tests. Existing cases keep every step and CHECK.
   - Tests: the four driver programs pass with the same cases as before.
2. **H723 rules** from the table above, for SPI, DMA, I2C, TIM and USART. The model acts like the chip: a write that the manual calls protected has no effect.
   - Tests: for each rule a case that breaks it on the bare registers and sees the breach, and one that keeps it.
   - The two orders of §55.4.14 are written and tested too, but off for the driver, with the reason beside them.
3. **Encoder inputs that settle (HD-11).** Model time passes with each read of CNT. A pin switched to the timer with its pull-up rises after a delay, passes the input
   filter and counts if the encoder already runs.
   - Tests: an encoder reads 0 after its start; the model counts 2 when a counter starts too early.
4. **F411 rules** from RM0383 and ES0287 for TIM, the I2C v1 slave and the SPI v1 slave. The SPI slave's test gets a hooked register block whose layout is
   checked against ST's header.
   - Tests: as in step 2.
5. **The joining files.** A program `stm32_glue_tests` compiles `bus_master` (`gpio`, `i2c`, `spi`), `motor_hw_stm32`, `servo_hw_stm32`, `reset_line_stm32` and `pins` with the
   real drivers on the H723 model, and the pin table of `stm32h723vgtx`.
   - Tests: pins and alternate functions, refused units and pins, a transfer on each bus, clearing a stuck I2C line, the DMA buffer pool and its third master, DIR before the
     compare value, the encoder's sign with A on CH2, a capped filter, two outputs on one timer, the servo's scaling and stop.
6. **Fault catalog.** `tools/faults/catalog/stm32.yaml` with the area `stm32` in `cases.yaml`:
   - PR-1 (`CFG2` after SPE), PR-2 in its new form, PR-3 (no settling), HD-10 (a late poll counts as a timeout) and one fault in a joining file.
   - The late poll already has a test since PR 290. Its entry says that the cause of HD-10 was never proven.
   - Each is run and seen to hold before it is committed.
7. **Docs.** A README beside the model with each rule, its section, and the rules that are off. Test sections of the driver and joining READMEs, the test rules in
   `firmware/test/CLAUDE.md`, and notes for SIM14 in the roadmap.

## Gate

The affected CI jobs. No `ci:full` and no bench run: no firmware source changes. The PR names what the tests add to the CI time.

## Exit criteria

- The entries for PR-1 to PR-3 hold in CI, PR-2 in its new form.
- Each rule names its section of the manual, and has a case that breaks it.
- `bus_master`, `motor_hw` and `servo_hw` are compiled and run in a test.
- No existing case lost a CHECK.
- No firmware source changed.
