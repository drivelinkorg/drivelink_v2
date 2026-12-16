# M10b — H723 fixture harness (Fixture Protocol v4 and measured outputs)

Approved on 2026-12-16. M10b extends the RP2350 Pico 2 HIL fixture and DriveLink HIL harness to measure the STM32H723's `actuator.pwm_dir`, `actuator.servo_pwm`, and `feedback.quadrature` hardware outputs on the bench, closing M8's deferred fixture-timed checks ([hardware checklist](../hardware-checklist.md)).

Base: `origin/main` at `604b6f5a`. Estimated size is about 2,000–2,700 changed lines. Difficulty 6/10, importance 7/10.

## Decisions

D-160 to D-162 in [decisions.md](decisions.md): Fixture Protocol v4 (`pio2` H723 capture on `GP4, 5, 11, 27` + `pio1` quad on `GP14/15` + `target_id` + `kMaxQuadEdgeHz = 1,000,000`), H723 `fixture_roles` on free header pins (`PD14, PC2, PA3, PD15, PE9, PA9`) with bare `servo` moving from `PE9` to `PA10`, and fail-closed `fixture_roles` qualification separate from `--suite recovery`.

## Facts checked

- `fixture/docs/protocol.md` and `protocol.hpp`: Fixture Protocol is at v3 (`kProtocolVersion = 3`, `kMaxCaptureChannels = 4`, `kMaxQuadEdgeHz = 500000U`, `CapH723Reset = 1U << 7`, roles `0..19`). Free RP2350 pins are `GP4, GP5, GP11, GP14, GP15, GP27, GP28`, and `pio2` (4 SMs) is completely unused.
- `fixture/src/capture_hw.cpp` & `quad_hw.cpp`: `fixture.lock` serializes all Pico access, so `pio0` (S3) and `pio2` (H723) never capture simultaneously and share the 4 existing DMA channels and 4×4,096-word RAM rings (`64 KiB`) with zero extra RAM or DMA channels. `pio1` `quad_out` requires two consecutive GPIOs (`GP14/GP15`).
- `hwcaps/defs/boards/weact_mini_stm32h723.yaml` + `vendor/stm32_open_pin_data`: `PD14` (`TIM4 CH3`), `PD15` (`TIM4 CH4`), `PC2`, `PA3` (`TIM15 CH2`, advanced/MOE), `PE9` (`TIM1 CH1`, 16-bit), `PA9` (`TIM1 CH2`, 16-bit), and `PA10` (`TIM1 CH3`, advanced/MOE) are all free header pins (`!reserved && !board_used`) and non-overlapping with the 9 remaining bare roles (`PB0, PC0, PB1, PC1, PA0, PA1, PB5, PB10, PA2`).
- At `240 MHz` APB1/APB2 timer clock (`tim_math.cpp`), the max hardware input filter (`ICxF=15, CKD=2`, 8 samples every `533.3 ns`) rejects pulses `< 3,733 ns` and passes `> 4,266 ns` (`D-156`). Raising `kMaxQuadEdgeHz` to `1,000,000` allows testing `250 kHz` pass (`8,000 ns` half-period) and `800 kHz` rejection (`2,500 ns` half-period) clearly outside the transition band.

## Steps

1. **Plan record and draft PR.** This file; status (`M10a` merged, `M10b` in progress); roadmap link; `D-160..D-162` in `decisions.md`; branch `multi_controller-phase-m10b` and draft PR into `main`.
2. **Fixture Protocol v4 and pure `fixture/common/` library.** Update `fixture/docs/protocol.md`, `protocol.hpp`, `pin_policy.*`, `codec.cpp`, `quad_schedule.cpp`, and `fixture/test/native/` tests (`--only native`).
3. **RP2350 fixture firmware.** Update `fixture/src/board_pins.hpp`, `capture_hw.cpp` (`pio2` bank `chan_mask & 0xF0` reusing the 4 DMA rings), `quad_hw.cpp` (`target_id` `0`/`2` muxing `GP9/10` and `GP14/15`), and `fixture/README.md` (`--only fixture`).
4. **Host bench library and inventory.** Update `host/test/bench/fixture.py` (`PROTO_VERSION = 4`, 8-channel `pio0`/`pio2` capture helpers, `target_id` on quad), `inventory.py` (`fixture_roles` validation and H723 fixture qualification), `h723_pins.py` (`timer_for`), unit tests, and `host/test/bench/README.md` (`--only hil-unit`).
5. **H723 measured fixture HIL tests and runner.** Add `host/test/hil/test_h723_fixture.py` (self-qual, PWM `5/20/100 kHz`, servo `50/100/333 Hz` MOE, shared `TIM4` motor + per-channel servo force holding while sibling releases, signed reversal rule, `<= 10 ms` DISARM, `100 ms` watchdog, 16-bit `±70,000` rollover + `500 kHz` + `1000 ns` + capped `3,733 ns` `800 kHz`/`250 kHz` encoder + `EncoderGlitchCapped`, and `>= 60 s` cross-clock sanity closing M8's deferred check). Update `conftest.py`, `tools/hil.py` (`--suite fixture`/`nightly`/`recovery` selection and `H723_AFFECTED`), `test_harness_unit.py`, and `tools/tests/hil/test_runner.py` (`--only hil-unit`).
6. **Docs, checklists, and local validation.** Update `docs/bench.example.toml`, `docs/bench.md`, `host/test/hil/README.md`, and `plans/hardware-checklist.md`; run `native`, `fixture`, `hil-unit`, `gen`, and `quick` locally at zero warnings.
7. **Approved bench runs and finish.** Under per-run user approval, wire the 6 H723 lines through `330 Ω`, flash Pico 2 to v4, run H723 `--suite fixture` and `--suite bare`, confirm S3 `--suite fixture` and M9c `recovery` `qual`, log rows in `plans/hardware-log.md`, update `plans/hardware-checklist.md`, mark `status.md` `in review`, and mark the PR ready (`ci:full`).

## Gate

Locally at zero warnings: `native`, `fixture` (run once locally on Windows because `fixture/` changes), `hil-unit`, `gen`, and `quick` before pushing. CI with the `ci:full` label (since `fixture/` protocol and `tools/hil.py` change; all jobs green at zero warnings). Bench under per-run approval: H723 `--suite fixture`, H723 `--suite bare`, S3 `--suite fixture`, and H723 `--suite recovery --only qual`.

## Exit criteria

- Fixture Protocol v4 builds warning-free on `native` and `fixture`, and passes all unit tests on host and fixture.
- H723 `fixture_roles` and bare `roles` sit cleanly on non-overlapping free header pins with fail-closed inventory validation.
- H723 `--suite fixture` verifies PWM, servo (`MOE`), shared-timer force holding, signed reversal, `DISARM`, `100 ms` watchdog, 16-bit rollover + capped-filter encoder, and cross-clock sanity on physical hardware.
- S3 `--suite fixture` and H723 `--suite recovery --only qual` continue to pass on Protocol v4, closing M8's deferred H723 fixture-timed check.
