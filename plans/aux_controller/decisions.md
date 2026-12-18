# Auxiliary controller — Decisions

Decisions taken with the user from 2026-12-17 on, `D-<n>`, in the order
taken ([agent workflow](../../docs/agent-workflow.md#initiative-folder)). A
later decision that changes an earlier one adds a row and marks the old one
"superseded by D-n"; rows are never deleted. The
decisions before that are in [design.md](design.md) (§2 and the sections
they shaped), the scopes in [implementation.md](implementation.md) (Phases
0–8 in its history), and the frozen [handoffs.md](handoffs.md).

| Id | Date | Area | Decision |
|---|---|---|---|
| D-1 | 2026-12-18 | F411 hardware | The F411 aux is a WeAct Black Pill F411CEU6 (25 MHz HSE, USB-C on PA11/PA12). It is flashed through the ROM USB DFU with `STM32_Programmer_CLI`, as the H723; the bench has no SWD probe. The app is linked at `0x08000000` until Phase 10 lays out the bootloader (design §13). |
| D-2 | 2026-12-18 | F411 firmware | The F411 aux runs FreeRTOS (the vendored kernel, ARM_CM4F port) with the shared STM32 `core_os`, like the S3 aux's task model, not bare metal. |
| D-3 | 2026-12-18 | F411 console | The F411's bench console (stats, counters, stack headroom) is USB CDC on the Black Pill's USB-C, the same cable as the DFU. SYSCLK is 96 MHz from the 25 MHz HSE so the PLL also gives the 48 MHz USB clock. |
| D-4 | 2026-12-18 | F411 pins | The F411 links over SPI2 on PB12–PB15 and I2C2 on PB10 (SCL) / PB3 (SDA), both ROM-bootloader buses (AN2606, verified in 9c/9d); I2C2 keeps TIM4's encoder pins (PB6/PB7) free. Both board builds reserve both buses' pins. TIM5 is the system µs clock (as the H723), so the F411's encoder timers are TIM1–TIM4. |
| D-5 | 2026-12-18 | Bench | The F411 bench checks use the WeAct H723 as the main, with its M11 aux harness (SPI2, I2C1 on PB8/PB9, PD10 reset line). |
| D-6 | 2026-12-18 | Reuse | Reuse over copies: the shared STM32 platform becomes family-neutral (F4 and H7); the H723's USB CDC transport moves into `firmware/platforms/stm32/usb/` with a per-family hook; a shared `aux_controller/runtime/` (link task, transport seam, stats) and an aux `Hal` over the `mod_motor`/`mod_servo` hardware seams serve every aux target, the S3 aux moved onto them; `bench_fw.py`'s ROM-DFU path serves the H723 and the F411. |
| D-7 | 2026-12-18 | Phases | Phase 9 splits into 9a (STM32 platform for the F4, F411 skeleton) and 9b (shared aux runtime, S3 moved), in parallel, then 9c (F411 on SPI), then 9d (F411 on I2C, two aux on one bus). Each proves its abstraction on the bench. Phase 10 depends on 9d. |
| D-8 | 2026-12-18 | Workflow | The plan commits (the 9a–9d split, the plans of 9a and 9b, and their review fixes) are the same commits on both branches. They hold only `plans/`, so neither PR depends on the other's code, and identical commits merge cleanly whichever lands first. |
| D-9 | 2026-12-18 | Bench | Every Phase 9 sub-phase runs its bench checks as Part 2 with `/bench-run` on the bench PC; its PR stays a draft until they pass. |
| D-10 | 2026-12-18 | Bench | `host/test/aux_hil_bench.py` runs the `closed-loop` and `motor` cases with the H723 main (Phase 9b), with the aux's motor and encoder pins as declared harness roles, so 9b, 9c and 9d use one setup. |
| D-11 | 2026-12-18 | Safety | The aux `Hal` over the motor and servo seams keeps the S3 aux's behaviour: an open is the seam open, a zero write and a released force; a close forces low, destroys the seam object and returns every pin of the channel to its reset state (S3: input with a weak pull-down; STM32: analog), also after a refused open; a zero is a zero duty, not a force. No safety rule changes. |
