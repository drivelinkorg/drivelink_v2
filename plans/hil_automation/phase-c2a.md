# Phase C2a — RP2350 Capture, GPIO, Quadrature, Protocol v2 & `FixtureClient` v2

[Roadmap](roadmap.md#phase-c--fixture-v1-f1f4-and-harness-v1) ·
[Design §12](design.md#12-fixture--rp2350) · [Status](status.md) ·
[Phase C1](phase-c1.md).
Branch `hil_automation-phase-c2a` targets `main` (`origin/main` at `08e48010`).

**Next:** Step 3 — Implement RP2350 Pico 2 firmware (`capture.pio`, `quad_out.pio`, `capture_hw`, `gpio_hw`, `quad_hw`, `self_qual_hw`, `main`).

## Goal

Add the RP2350 fixture's measurement and stimulus engines on top of C1:
cycle-locked `pio0` edge-timestamp capture with DMA rings, overflow reporting,
on-fixture `ChannelSummary` reductions, and `0x81` `BULK_EDGE_STREAM`;
firmware-enforced GPIO read/drive (`PinPolicy`); `pio1` 150 MHz quadrature and
glitch generator with `TXSTALL` detection and automatic Hi-Z teardown; `LoopPinOps`
`GP0` handoff verification with a native unit test; expanded `SELF_QUAL` +
per-run `GET_CLOCK` host sanity check; **Fixture Protocol v2** (`kProtocolVersion = 2`)
and `FixtureClient` v2; and C2a bench preparation (`330 Ω` resistors on the
self-qual loop, `[fixture]` in `C:\hil\bench.local.toml`, and `COM3` reflashed to
current `main` v13 `normal`).

C2b will follow in its own PR to wire Harness v1 signal channels (`GP6–10` → S3
`39, 40, 16, 17, 18`), qualify wired `harness.roles`, enforce `bench.lock` →
`fixture.lock` ordering, add the C2 fixture HIL tests, wire automatic EN reset
recovery into `tools/hil.py`, and join `fixture` to `nightly`.

## Decisions

| # | Decision | Why |
|---|---|---|
| D1 | **Split C2 into C2a and C2b.** | Full C2 is ~5,500–7,000 lines, over the ~3,000-line target and 4,000-line split threshold. |
| D2 | **Fixture Protocol v2 (`kProtocolVersion = 2`).** | Clean version bump with no backward compatibility (`fixture/CLAUDE.md`) for new opcodes (`0x05–0x0F`, `0x81`), capability bits, and `HELLO`/`SELF_QUAL` fields. |
| D3 | **Hybrid capture (`pio0` 30.0 MHz + on-fixture summary + `0x81` bulk stream).** | Exact 5-cycle counter (`33.33 ns/tick`, exact `30 ticks/µs`), cycle-locked SMs via `pio_enable_sm_mask_in_sync()`, 4,096-word DMA rings, `RXSTALL` + ring overflow tracking, fast steady summaries, and raw multi-channel traces on `0x81`. |
| D4 | **Firmware-enforced `PinPolicy` (`fixture/common/pin_policy.hpp`).** | Refuses output config/writes on `GP6–8` (`ReadOnly`), `GP2–3` (`ReadOnly`), `GP18–21` (`ResetOnly`), and `Reserved` pins inside the RP2350 firmware itself so no host bug can contend with S3 outputs. |
| D5 | **`pio1` 150 MHz (`6.67 ns`) quadrature + glitch generator with `TXSTALL` detection.** | One 3-instruction `quad_out` program supports `1 Hz–500 kHz`, exact finite/continuous counts, short-dwell and transition-bounce glitches (`20–50,000 ns`), hardware `FDEBUG.TXSTALL` failure detection, and safe Hi-Z (`GPIO_IN`) release on stop/disconnect/reset. |
| D6 | **`LoopPinOps` `GP0` handoff guard + native test.** | Enforces PWM slice disable, `GPIO_FUNC_SIO` input check, and `GP2` quiescence before quadrature starts; tested natively with fault injection. |
| D7 | **Three-layer clock & capture verification (honest wording).** | Intra-Pico PWM-to-PIO + `10 ms` `clk_sys` check shares the 12 MHz crystal (proving the capture path and `PLL_SYS` ratio, not the crystal). Every run adds host-vs-Pico `GET_CLOCK` (`±0.5%` over `≥ 60 s`). C2b adds a one-time logged S3 40 MHz cross-check replacing the external scope comparison until a scope/LA is on the bench. |
| D8 | **Safety-rule-derived DISARM limits.** | Explicit `DISARM` forces outputs low `≤ 10 ms` after reply (`core_monitor` 10 ms period; nominal `≤ 1 ms`); `watchdog_ms = 100 ms` active window `[98 ms, 115 ms]` on pure fixture timestamps; `0` stray edges for `≥ 200 ms`. |

## PIO Budget & `300,000`-Tick Derivation

- `pio0` (4 SMs): Shared `capture_edge` program (`SM0–SM2` = `GP6/7/8`, `SM3` = spare; `SELF_QUAL` uses `SM0–SM1` on `GP2/3`).
- `pio1` (4 SMs): `quad_out` (`SM0` = `GP9/10` or `GP0/1` during `SELF_QUAL`), ready for D1 plant emulation.
- `pio2` (4 SMs): Free for D2/D3 (I2C/UART) and E (SPI/I2C tap & faults).
- **`300,000`-tick check:** `kCaptureCyclesPerTick = 5U` → `capture_tick_hz = 150,000,000 / 5 = 30,000,000 Hz` (`30 ticks/µs`). Over `10 ms` (`10,000 µs` via XOSC `time_us_64()`): `1,500,000 sys_clk cycles / 5 = 300,000` ticks (`±0.5%`). Computed from `capture_tick_hz`, never a literal.

## Stated Resolution & Tolerances

| Measurement | Resolution | `SELF_QUAL` Check & Tolerance | S3 / M10 HIL Pass Criterion |
|---|---|---|---|
| Capture timestamp & clock | `33.33 ns` (`30.0 MHz`) | `10 ms` `time_us_64()` vs `pio0`: `±0.5%` | Host `GET_CLOCK`: `±0.5%` (`≥ 60 s`) or dynamic (`≥ 5 s` `-k`) |
| PWM freq & duty (`5–100 kHz`) | `≤ 0.33%` 1-cycle @ `100 kHz` | `1k@50%`, `20k@25%`, `100k@75%`: period `±0.5%` (min `±2` ticks), duty `±1.0%` | Freq `±1.0%`; duty `±max(1.0%, 1 MCPWM step)` |
| Servo pulse & period (`50/100/333 Hz`) | `33.33 ns` | `50 Hz / 1500 µs`: period `±0.5%`, pulse `±0.5 µs` | Freq `±1.0%`, pulse `±3.0 µs`, `0` idle glitches (`S5-2`) |
| Reversal rule (`pwm` + `dir`) | `±33.33 ns` cycle-locked | Cycle-locked `pio0` SM0+SM1 | `0` DIR edges during PWM high; `≥ 1` full zero-duty period before DIR flip |
| Explicit DISARM-to-safe | `33.33 ns` | Capture path + `GET_CLOCK` | Forced low `≤ 10 ms` after `DISARM` reply, `0` edges `≥ 200 ms` |
| Watchdog-to-safe (`100 ms`) | `33.33 ns` (fixture timestamps) | Capture path | Active window `[98 ms, 115 ms]`, `0` edges `≥ 200 ms` |
| Quadrature & glitches | `6.67 ns` (`150 MHz`); `1 Hz–500 kHz`; `20–50,000 ns` | `1 kHz` fwd & `50 kHz` rev: rate `±1.0%`, dir exact, phase `90° ± 15°`, `tx_underruns == 0`, `handoff_ok == 1` | Exact count `±0` (incl. `±70,000` overflow), `tx_underruns == 0`, filter cutoff & bounce rejection |

## Steps

- [x] **1. Branch from `origin/main` (`08e48010`) and update HIL planning docs.**
  - Mark C1 merged (`#252`) in `status.md`, split C2 into `C2a` and `C2b`.
  - Update `design.md` §12.3–12.4 and `roadmap.md` Phase C; write `phase-c2a.md`.
- [x] **2. Fixture Protocol v2, pure `fixture/common/` library, and native tests.**
  - Update `fixture/docs/protocol.md`, `fixture/README.md`, `protocol.hpp`, `codec.*`, `self_qual.*`.
  - Add `pin_policy.*`, `capture_reduce.*`, `quad_schedule.*` + native tests in `fixture/test/native/` and `firmware/test/native/CMakeLists.txt`.
  - *Tests:* `python tools/validate.py --only native`.
- [ ] **3. RP2350 Pico 2 firmware (`fixture/pio/`, `fixture/src/`).**
  - Replace `self_qual.pio` with production `capture.pio` (`pio0`) and `quad_out.pio` (`pio1`).
  - Add `capture_hw.*`, `gpio_hw.*`, `quad_hw.*`; update `board_pins.hpp`, `self_qual_hw.cpp`, `main.cpp`, `fixture/CMakeLists.txt`.
  - *Tests:* `python tools/validate.py --only fixture` and `python tools/validate.py --only native` at zero warnings.
- [ ] **4. Host `FixtureClient` v2, reductions, and unit tests (`host/test/bench/`).**
  - Update `host/test/bench/fixture.py`, `host/test/bench/tests/test_fixture.py`, `host/test/bench/README.md`, and `tools/tests/test_bench_fw.py` (if needed).
  - *Tests:* `python tools/validate.py --only hil-unit` and `python tools/validate.py quick`.
- [ ] **5. C2a bench verification (per-step user approval required).**
  - **5a:** Fit `330 Ω` resistors on self-qual loop (`GP0→GP2`, `GP1→GP3`).
  - **5b:** Flash C2a UF2 to Pico 2 (`4BDA4C051B115DBB`), verify `HELLO` v2, `SELF_QUAL` v2 (`handoff_ok == 1`, `clk_pass == 1`), `60 s` `GET_CLOCK` sanity check, `PinPolicy` refusals, `0x81` bulk capture, quad + glitch + Hi-Z teardown on port close.
  - **5c:** Add `[fixture]` (`board_id = "4bda4c051b115dbb"`, `picoboot_serial = "4BDA4C051B115DBB"`, `reset_targets = { main = 0 }`) to `C:\hil\bench.local.toml`.
  - **5d:** Reflash `COM3` (`1cdbd446ff38`) to current `main` v13 `normal` (`bench_fw.py normal`) and verify disarmed `1000/100 Hz` loops-only layout + `bench-crash` refused.
- [ ] **6. Final checks, records, PR into `main`, and stop.**
  - Run `python tools/validate.py --only fixture` and `python tools/validate.py quick`.
  - Update `plans/hardware-log.md`, `plans/hardware-checklist.md#board-state`, `plans/hil_automation/status.md`, and tick `phase-c2a.md`.
  - Open PR `hil_automation-phase-c2a` → `main` (`ci:full` label).

## Gate

- Locally: `python tools/validate.py --only native`, `python tools/validate.py --only fixture`, `python tools/validate.py --only hil-unit`, `python tools/validate.py quick`, zero warnings.
- CI: PR into `main` with `ci:full` label, every job green.
- Bench: 5a–5d verified and logged.

## Exit criteria

- [ ] `fixture/` builds cleanly with zero warnings (`drivelink_fixture.uf2`) and passes all `fixture/test/native/` tests.
- [ ] `FixtureClient` v2 passes golden-vector, bulk-reassembly, clock-check, and host-reduction tests (`hil-unit`).
- [ ] Pico 2 self-qual (`330 Ω` loop), `60 s` `GET_CLOCK` sanity check, firmware `PinPolicy` refusals, `0x81` capture, and quadrature+glitch pass on bench; `COM3` refreshed to `main` v13 `normal`; `[fixture]` added to `C:\hil\bench.local.toml`.
