# Phase C1 — RP2350 Fixture Skeleton, Protocol v1, Reset Lines & Harness v1

[Roadmap](roadmap.md#phase-c--fixture-v1-f1f4-and-harness-v1) ·
[Design §12](design.md#12-fixture--rp2350) · [Status](status.md).
Branch `hil_automation-phase-c1` targets `main` (`origin/main` at `2467e6f`).
M7c is merged; `hil_automation` is retired (no sync PR).

**Next:** Step 5 — Generalized lock & inventory (M8-ready), `host/test/bench/fixture.py`, `bench_fw.py fixture`, and docs.

## Goal

Stand up the RP2350 (Raspberry Pi Pico 2) HIL fixture firmware skeleton, versioned binary host protocol v1 (`fixture/docs/protocol.md`) with pure C++20/Python codecs and native/unit tests, strict open-drain reset and boot lines, self-qualification loop, generalized fixture lock and inventory schema shaped for M8, `bench_fw.py fixture` (`picotool`), `fixture` validation check and CI job, `/hil-phase` skill, and Harness v1 wiring plan.

## Decisions

| # | Decision | Why |
|---|---|---|
| D1 | **Board: Raspberry Pi Pico 2 (`RP2350A`).** 4 MB flash, 26 usable GPIOs (`GP0–22`, `GP26–28`), onboard LED `GP25`; bench unit serial `4BDA4C051B115DBB`. | Matches exact RP2350A hardware on hand. |
| D2 | **Flashing: `picotool` over PICOBOOT USB.** `USB\VID_2E8A&PID_000F&MI_01` binds `WINUSB` automatically via RP2350 WCID (no Zadig). Pinned prebuilt `picotool` via `setup_windows.py picotool`; firmware supports `REBOOT_TO_BOOTSEL` (`rom_reset_usb_boot`); CMake sets `PICO_NO_PICOTOOL=1` and emits `.uf2` via `tools/bin2uf2.py`. | Enables buttonless reflashing via `bench_fw.py fixture --via-port` while keeping CI builds offline and reproducible. |
| D3 | **SDK & `vendor/`: pinned `pico-sdk` `2.2.0` + `vendor/tinyusb`.** Pin `pico-sdk` `2.2.0` archive by SHA-256 in `setup_windows.py pico` and `setup_linux.sh arm` (`image-arm`), reuse M6 Arm `14.3.rel1`, add untouched RP2040/RP2350 TinyUSB DCD files under `tinyusb` in `vendor/MANIFEST`, and check `fixture/notices/` in `gen`. | Reuses existing Arm toolchain and single TinyUSB source without duplicating third-party trees. |
| D4 | **Fixture protocol v1 (`fixture/docs/protocol.md`).** COBS (`0x00` delimiter) + CRC-16/CCITT-FALSE (`0x1021`/`0xFFFF`); header `msg_type u8 \| seq u16 LE \| flags u8`; control req `0x01–0x3F` (`HELLO`, `RESET_TARGET`, `SELF_QUAL`, `REBOOT_TO_BOOTSEL`), rsp `0x40–0x7F` (`status u8` + body), bulk `0x80–0xBF` reserved for C2/E; strict `proto_ver == 1` check; USB CDC dev ID `1209:0011` with chip unique serial. | Clean binary framing shared with DriveLink CRC-16, non-blocking bulk demuxing, and explicit version refusal matching DriveLink wire rules. |
| D5 | **Self-qualification loop pairs.** Two shared loop pairs on the Pico 2 (`GP0 → GP2` and `GP1 → GP3`, each via `330 Ω`): PWM self-qual drives `GP0` at `1 kHz`, `20 kHz`, `100 kHz` and measures period/duty on `GP2`; quadrature self-qual drives A/B on `GP0/GP1` at `1 kHz` fwd and `50 kHz` rev and measures rate, 90° phase, and direction on `GP2/GP3`. | Covers both PWM and quadrature self-qualification (design §12.4) with only 4 Pico 2 GPIOs. |
| D6 | **Harness v1 scope & pinout.** S3-only signal channels + S3 main & aux open-drain reset lines (H723 stays unloaded until M8/M10; `target_id` reserves room for H723 later). Design §12.5 S3 pinout kept except `servo` moves `GPIO41 → GPIO16` so both BNO055 pins (`41/42`) stay free. **C1 wires only the self-qual loop and S3 `EN`/`GPIO0` reset lines** (leaving `39/40/41/42/47` bare until C2 qualifies wired roles). | Preserves BNO055 bench pins and keeps A3/A4 bare-board conformance passing until C2 qualifies wired `harness.roles`. |
| D7 | **Lock, inventory, and skill.** Generalize `host/test/bench/lock.py` (`resource_lock_path`) so main stays `build/hil/bench.lock` and fixture uses `build/hil/fixture.lock` (`DRIVELINK_FIXTURE_LOCK`), extensible by M8 (D-53); extend `[fixture]` in `inventory.py` with `board_id`, `picoboot_serial`, and `reset_targets`; add `/hil-phase` skill. | Prevents fixture operations from blocking or colliding with main-board runs and avoids rework in M8. |

## Harness v1 Pin Map

Every signal and reset line uses a `330 Ω` series resistor and a common GND between boards. Open-drain reset lines (`GP18–21`) initialize Hi-Z with pulls disabled, preload output `0`, and only ever toggle `GPIO_OUT` (low) ↔ `GPIO_IN` (release).

| Group | Role | Pico 2 GPIO | RP2350 Function | Target Side | Wired in |
|---|---|---|---|---|---|
| Self-qual | `loop_tx0`, `loop_tx1` | `GP0`, `GP1` | PWM0 / PIO0 out | → `GP2`, `GP3` via `330 Ω` | **C1** |
| Self-qual | `loop_rx0`, `loop_rx1` | `GP2`, `GP3` | PIO1 capture in | ← `GP0`, `GP1` via `330 Ω` | **C1** |
| Reset (target 0) | `main_en`, `main_boot` | `GP18`, `GP19` | Open-drain GPIO | S3 `EN`, `GPIO0` via `330 Ω` | **C1** |
| Reset (target 1) | `aux_en`, `aux_boot` | `GP20`, `GP21` | Open-drain GPIO | Aux S3 `EN`, `GPIO0` via `330 Ω` | E (opt. C2) |
| Capture (C2) | `pwm`, `dir`, `servo` | `GP6`, `GP7`, `GP8` | PIO capture 0–2 | S3 `GPIO39`, `40`, `16` *(was 41)* | C2 |
| Quad out (C2) | `enc_a`, `enc_b` | `GP9`, `GP10` | PIO quad out | S3 `GPIO17`, `18` | C2 |
| I2C target (D2) | `imu_sda`, `imu_scl` | `GP12`, `GP13` | `I2C0` / PIO | S3 `GPIO8`, `9` | D2 |
| UART (D3) | `uart_tx`, `uart_rx` | `GP16`, `GP17` | `UART0 TX / RX` | S3 `GPIO21` (RX), `47` (TX) | D3 |
| Status LED | `led` | `GP25` | Onboard LED | Internal | **C1** |
| Free / Phase E | Spare / Aux tap / Future H723 | `GP4`, `5`, `11`, `14`, `15`, `22`, `26–28` | PIO / GPIO | Unconnected (9 GPIOs free) | C2 / E / M10 |

## Files

- `plans/hil_automation/phase-c1.md`, `plans/hil_automation/roadmap.md`, `plans/hil_automation/design.md`, `plans/hil_automation/status.md`
- `.claude/skills/hil-phase/SKILL.md`, `.agents/skills/hil-phase/SKILL.md`
- `vendor/MANIFEST`, `vendor/tinyusb/...`
- `tools/bin2uf2.py`, `tools/tests/test_bin2uf2.py`, `tools/setup_windows.py`, `tools/setup_linux.sh`, `tools/tests/test_setup_windows.py`
- `tools/validation/{config.py,toolchains.py,checks.py,plans.py,ci_affected.py,ci_images.py}`, `tools/version.py`, `.github/workflows/ci.yml`, `tools/tests/validate_tests/{test_affected.py,test_workflows.py,test_ci_images.py}`
- `fixture/CLAUDE.md`, `fixture/README.md`, `fixture/CMakeLists.txt`, `fixture/docs/protocol.md`, `fixture/notices/{notices.json,THIRD_PARTY_NOTICES.txt}`
- `fixture/common/{CMakeLists.txt,include/drivelink/fixture/*.hpp,src/*.cpp}`
- `fixture/test/native/{test_cobs.cpp,test_codec.cpp,test_self_qual.cpp}`, `firmware/test/native/CMakeLists.txt`
- `fixture/pio/self_qual.pio`, `fixture/src/{board_pins.hpp,tusb_config.h,usb_descriptors.cpp,reset_lines.hpp,reset_lines.cpp,self_qual_hw.hpp,self_qual_hw.cpp,main.cpp}`
- `host/test/bench/{__init__.py,lock.py,inventory.py,fixture.py,README.md}`, `host/test/bench/tests/{test_lock.py,test_inventory.py,test_fixture.py}`, `docs/bench.example.toml`
- `tools/bench_fw.py`, `tools/tests/test_bench_fw.py`, `docs/bench.md`, `docs/development.md`
- `plans/hardware-checklist.md`, `plans/hardware-log.md`

## Steps

- [x] **1. Branch, plan, roadmap/design fixes, and `/hil-phase` skill.**
  - Branch `hil_automation-phase-c1` from `origin/main` (`2467e6f2`).
  - Record `phase-c1.md`, fix stale Workflow step 1 in `roadmap.md`, update `design.md` §12.4–12.5, set C1 `in progress` in `status.md`, add `.claude/skills/hil-phase/SKILL.md` and `.agents/skills/hil-phase/SKILL.md`.
- [x] **2. Pico SDK pinning, `vendor/MANIFEST`, notices, `bin2uf2.py`, validation check, and CI.**
  - Add untouched RP2040/RP2350 TinyUSB DCD files under `tinyusb` in `vendor/MANIFEST` (`vendor.py fetch tinyusb` + `--check`).
  - Pin `pico-sdk` `2.2.0` and prebuilt `picotool` in `tools/validation/{config.py,toolchains.py}`, `tools/setup_windows.py`, and `tools/setup_linux.sh`.
  - Add `tools/bin2uf2.py` + `tools/tests/test_bin2uf2.py`.
  - Add `fixture/notices/notices.json` + `THIRD_PARTY_NOTICES.txt` (checked in `plan_gen`).
  - Add `fixture` check (`plans.py`, `checks.py`), `CI_JOBS['fixture']`, `image-arm` job entry (`ci_images.py`), `.github/workflows/ci.yml` `fixture` job, and `validate_tests/` updates.
  - *Tests:* `python tools/validate.py --only gen`.
- [x] **3. Fixture protocol v1 spec, pure C++20 codec (`fixture/common/`), and native tests.**
  - Write `fixture/docs/protocol.md`, `fixture/CLAUDE.md`, `fixture/README.md`.
  - Implement `fixture/common/` (`cobs`, `crc16`, `protocol`, `codec`, `self_qual`) with zero Pico SDK dependencies and `-Wall -Wextra -Werror`.
  - Add `fixture/test/native/{test_cobs.cpp,test_codec.cpp,test_self_qual.cpp}` into `firmware/test/native/CMakeLists.txt`.
  - *Tests:* `python tools/validate.py --only native`.
- [x] **4. RP2350 Pico 2 fixture firmware (`fixture/`).**
  - Install pinned SDK & `picotool` on Windows (`setup_windows.py pico` & `picotool`).
  - Add `fixture/CMakeLists.txt` (linked in `tools/version.py`), `fixture/pio/self_qual.pio`, and `fixture/src/` (`board_pins.hpp`, `tusb_config.h`, `usb_descriptors.cpp`, `reset_lines.*`, `self_qual_hw.*`, `main.cpp`).
  - *Tests:* `python tools/validate.py --only fixture` and `python tools/validate.py --only gen` at zero warnings.
- [ ] **5. Generalized lock & inventory (M8-ready), `host/test/bench/fixture.py`, `bench_fw.py fixture`, and docs.**
  - Generalize `host/test/bench/lock.py` (`resource_lock_path`, `fixture_lock_path`, `require_fixture_access`) + `test_lock.py`.
  - Extend `FixtureSpec` in `host/test/bench/inventory.py` + `docs/bench.example.toml` + `test_inventory.py`.
  - Add `host/test/bench/fixture.py` + `test_fixture.py` (sharing golden byte vectors with `test_codec.cpp`).
  - Add `bench_fw.py fixture` + `tools/tests/test_bench_fw.py`, update `host/test/bench/README.md`, `docs/bench.md`, `docs/development.md`.
  - *Tests:* `python tools/validate.py --only hil-unit` and `python tools/validate.py quick`.
- [ ] **6. Bench verification (per-step user approval required).**
  - **6a (unwired Pico 2):** Flash via `bench_fw.py fixture --serial 4BDA4C051B115DBB`, verify CDC `1209:0011` + `HELLO` + `SELF_QUAL` failing cleanly without jumpers + `REBOOT_TO_BOOTSEL` `--via-port` reflash.
  - **6b (self-qual loop wired after approval):** Wire `GP0 → 330 Ω → GP2` and `GP1 → 330 Ω → GP3`, ask before running `SELF_QUAL`, verify all 3 PWM frequencies + 2 quadrature rates pass within tolerance.
  - **6c (open-drain S3 reset lines wired after approval):** Wire common GND + `GP18 → 330 Ω → S3 EN` and `GP19 → 330 Ω → S3 GPIO0`, ask before pulsing `RESET_TARGET` (`PULSE_RESET`, `ENTER_BOOTLOADER` + recovery) on bare disarmed S3 `COM3`, verify `info` + layout + disarm intact and independent `bench.lock` / `fixture.lock`.
- [ ] **7. Final checks, records, PR into `main`, and stop.**
  - Run `python tools/validate.py --only fixture` and `python tools/validate.py quick` at zero warnings.
  - Update `plans/hardware-log.md`, `plans/hardware-checklist.md#board-state`, `plans/hil_automation/status.md` (handoff + notes for C2 and M8), and tick `phase-c1.md`.
  - Open PR into `main` with `ci:full` label naming what ran locally and what is left to CI; record PR link in `status.md` and stop before C2.

## Tests

- **Generator & notices (`gen`):** `vendor.py --check`, `version.py --check`, `fixture/notices/`, `test_bin2uf2.py`, `test_setup_windows.py`, `validate_tests/`.
- **Native C++ (`native`):** `test_cobs.cpp`, `test_codec.cpp`, `test_self_qual.cpp` with `-Wall -Wextra -Werror`.
- **HIL unit (`hil-unit`):** `test_lock.py`, `test_inventory.py`, `test_fixture.py`, `test_bench_fw.py`.
- **Firmware build (`fixture`):** Arm GCC 14.3.1 + Pico SDK 2.2.0 (`rp2350-arm-s`), zero warnings, verified RP2350 `IMAGE_DEF` UF2.

## Gate

- Locally: `python tools/validate.py --only fixture`, `python tools/validate.py quick`, zero warnings.
- CI: PR into `main` with `ci:full` label (new `fixture` check + `setup_linux.sh`/`image-arm`), every job green.
- Bench: 6a (unwired `HELLO` + negative `SELF_QUAL` + `--via-port` reflash), 6b (wired self-qual loop pass), 6c (open-drain S3 `PULSE_RESET` + `ENTER_BOOTLOADER` + normal recovery on `COM3`), all logged.

## Bench runs

```powershell
python tools/bench_fw.py fixture --serial 4BDA4C051B115DBB
python tools/bench_fw.py fixture --via-port COM<n> --serial 4BDA4C051B115DBB --no-build
```

## Exit criteria

- [ ] `fixture/` builds cleanly with zero warnings locally and in CI (`fixture` check & job), producing `drivelink_fixture.uf2`.
- [ ] `fixture/docs/protocol.md` specifies Fixture Protocol v1, and both `fixture/common/` and `host/test/bench/fixture.py` pass identical golden-vector codec tests.
- [ ] Self-qualification passes on the wired Pico 2 (`GP0→GP2`, `GP1→GP3` via `330 Ω`) across 3 PWM frequencies and 2 quadrature rates.
- [ ] Open-drain reset lines (`GP18/19` via `330 Ω`) pulse reset and enter ROM bootloader on the bare S3 (`COM3`) and recover cleanly with layout and disarmed state intact.
- [ ] Generalized `resource_lock_path` (`fixture.lock` vs `bench.lock`) and `[fixture]` inventory schema land ready for M8.
- [ ] Bench runs logged in `plans/hardware-log.md`, board state updated in `plans/hardware-checklist.md`, and `plans/hil_automation/status.md` updated with PR link and C2/M8 handoff notes.
