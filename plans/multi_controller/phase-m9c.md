# M9c — Fixture-driven H723 recovery cases

Approved on 2026-12-15. M9c turns the loader's recovery checks into HIL
cases that the RP2350 fixture drives and measures: an open-drain line to the
WeAct's NRST and a read of the loader LED (PE3). They no longer depend on
someone timing an LED by eye or pressing NRST at the right moment. On
2026-12-15 the hand-timed install power cuts were inconclusive (the cut may
have landed after the copy), and the 3-fault and 3-hang holds were deferred
([hardware checklist](../hardware-checklist.md#m9a-h723-loader-and-ota)).

Base: `origin/main` at `ce399da`. Only the boards are on the bench: no load
switch and no switchable hub. Estimated size is 1,800–2,400 changed lines.
Difficulty 6/10, importance 6/10 (the loader change, D-150).

Coding runs in cloud agent sessions to a reviewed PR with CI green. The PR
stays open until the HIL run on Tarun's PC passes; the PC session fixes what
the run finds and pushes to the same branch (D-152).

## Wiring (once, by hand, boards unplugged)

| From | To | Notes |
|---|---|---|
| Pico `GP22` | WeAct NRST | Open-drain only: the fixture pulls low or releases. `RESET_TARGET` target 2, Fixture Protocol v3 (D-149). |
| WeAct NRST | WeAct 3V3 through 4.7–10 kΩ | Keeps the H723 out of reset while the Pico reboots: RP2350 pads come out of reset with the internal pull-down on (D-151). |
| WeAct PE3 | Pico `GP26` through 330 Ω | Loader and app LED, push-pull and active-high, read by the fixture. |
| WeAct GND | Pico GND | Explicit reference; both boards are USB-powered from the same PC. |

K1 and BOOT0 stay manual: both are active-high, and the fixture never drives
3.3 V onto a target pin.

## Steps

1. **Fixture firmware and Fixture Protocol v3** (D-149). `proto_ver`
   becomes 3; the host's `FixtureClient` refuses any other version, so the
   PC reflashes the fixture before the next S3 or H723 fixture run.
   `RESET_TARGET` accepts target
   2, the H723 NRST on `GP22`: `RELEASE`, `PULSE_RESET` and `HOLD_RESET`;
   `ENTER_BOOTLOADER` returns `ERR_BAD_ARG` (there is no BOOT line), and
   `lines_state` bit 1 stays 0. Pin policy: `GP22` `ResetOnly`, `GP26`
   `ReadOnly`. `HELLO` gains capability bit 7 `CAP_H723_RESET` and two
   channel roles (`H723_NRST` as `ResetOd`, `H723_LED` as an input).
   Released reset lines have the pad input buffer off (RP2350-E9), and
   `safeReleaseAllOutputs()` releases target 2. `fixture/docs/protocol.md`,
   `fixture/common/`, `host/test/bench/fixture.py` and the golden tests
   change together. Tests: `fixture/test/native` (codec, pin policy),
   `host/test/bench/tests/test_fixture.py`.
2. **Host fixture library and inventory.** `FixtureClient` gets target 2,
   the capability check and `led_trace()`, which polls `GPIO_READ` on the
   LED pin at about 200 Hz with the fixture's uptime stamps. A pure LED
   decoder classifies a trace: heartbeat (120 ms on per second), N-blink
   codes, install (400/100 ms), rollback (100/400 ms) and DFU arming
   (50/50 ms), with the start time of each pattern. NRST pulses are
   bracketed with `GET_CLOCK` so their times share the LED trace's clock.
   `open_fixture_for_reset(inventory, board='h723')` holds
   `bench-h723.lock` then `fixture.lock`. The H723 inventory entry may add
   the `fixture` tag beside `bare` and a `fixture` table (`reset_target =
   2`, `led = 26`); without it the recovery cases report deferred.
   Tests: decoder tests on synthetic traces (jitter, missed samples, pattern
   changes), inventory and lock tests, `docs/bench.example.toml`.
3. **Loader: double NRST in a hold requests ROM DFU** (D-150). When the
   loader enters a hold (no valid app, image corrupt, the 3-fault or 3-hang
   hold, NOR failure) it writes a retained marker in SRAM4. A pin-reset boot
   that finds the marker waits 0.5 s showing the DFU arming pattern; a
   second pin reset inside that window jumps to ROM DFU, otherwise the
   loader clears the marker and retries as today. Power-on and software
   resets ignore the marker. The decision logic is pure and shared with the
   loader's other boot checks. Tests: native tests of the marker and window
   logic (single pulse retries, double pulse requests DFU, stale or torn
   marker ignored, non-pin resets ignored), `fw-h723`.
4. **Loader resumed-step diagnostic** (D-154). The app reports a new warning
   diag code, `OtaLoaderResumed` (arg0 install or rollback, arg1 the step and
   the 128 KB sector), once at boot when the boot-state journal shows the
   loader resumed an operation. The recovery cases use it to prove which
   step the NRST hit. An additive entry in `protocol/defs/diag_codes.yaml`
   with regenerated outputs. Tests: native tests of the journal view that
   detects a resume.
5. **Recovery cases and runner** (D-153). `host/test/hil/test_h723_recovery.py`,
   all on the unloaded, pinless WeAct under `bench-h723.lock` then
   `fixture.lock`, each ending on the normal image, saved layout and
   settings, disarmed, verified under a recovery record:
   - `h723_fixture_qual` (first in every run): an NRST pulse resets the
     uptime; a 5 s LED trace decodes as the heartbeat; the line is released.
   - `install_reset[early, middle, late]`: a calibration install of image B
     times the install pattern; then NRST at offsets inside the backup copy
     and inside internal programming. The next boot resumes the install
     pattern, `OtaLoaderResumed` names the step, and B runs pending
     confirmation.
   - `rollback_reset[early, late]`: B uploaded unconfirmed, NRST starts the
     rollback, a second NRST at an offset inside the rollback pattern. The
     next boot resumes it, and A runs confirmed in its earlier slot.
   - `unconfirmed_rollback`: B unconfirmed, one NRST, the rollback pattern,
     A confirmed.
   - `erased_app_hold`: app erased over reboot-to-loader DFU, NRST, the LED
     shows 2 blinks and no CDC enumerates; a double NRST reaches ROM DFU and
     the runner restores A over DFU.
   - `startup_hold[fault, hang]`: the `fault` and `hang` startup-test images
     over DFU; after the third failure the LED shows 7 blinks (usage fault)
     or 8 (watchdog); one NRST retries and holds again; a double NRST
     reaches ROM DFU and the runner restores A.
   - `install_time_capacity`: an app padded near the 896 KiB capacity; the
     install time read from the LED plus the confirm fits the CLI's 30 s
     reconnect window, or the time is recorded for a follow-up.
   `tools/hil.py` gains the `recovery` suite (`--board h723 --suite
   recovery`), selected for changes to the loader, the shared update
   library, the OTA backend and the fixture reset paths. It is not in the
   nightly. `hil.py recover` restores a board stuck in a hold with the
   double NRST when the inventory declares the fixture. Tests:
   `tools/tests/hil/` with a fake fixture and CLI (case planning, recovery
   record, restore, suite selection), and the case logic against vdev where
   it applies.
6. **Docs and plans.** `docs/bench.md` (wiring, the `recovery` suite, what
   stays manual), `firmware/targets/stm32h723/README.md` (hold recovery and
   LED table), `host/test/bench/README.md`, `host/test/hil/README.md`,
   `fixture/README.md`, the hardware checklist's M9c section with the
   manual leftovers, design and roadmap notes.
7. **Review and CI.** An independent review of the whole diff with the
   findings fixed. A failing CI job is fixed and pushed at once, without
   waiting for the rest of the run. Every CI job green with `ci:full`. The
   PR is then marked ready with the PC steps in its description, and stays
   open for the bench run.

## Gate and exit criteria

- While iterating: `native`, `fixture`, `fw-h723`, `hil-unit`, `gen`,
  `quick` before pushing. The PR runs with `ci:full`, which includes
  `host-win`.
- Exit: every CI job green at zero warnings; the PC run below passed with
  its fixes on the branch and CI green again; rows in the
  [hardware log](../hardware-log.md), numbers in the PR description,
  checklist entries ticked or deferred with a named phase. Merge on Tarun's
  word after that (D-152).

## Bench runs (Tarun's PC, Claude Code session, WeAct unloaded and pinless)

| Step | Who | What |
|---|---|---|
| P0 | By hand | Unplug both boards, wire as above, plug back in. |
| P1 | Tools | `python tools/bench_fw.py fixture` (reboot to BOOTSEL and picotool). Add the H723 fixture lines to `bench.local.toml` (show the diff first). |
| P2 | Tools | `python tools/bench_fw.py h723 --via-port COM10` flashes the new loader and app over reboot-to-loader and ROM DFU. |
| P3 | Tools | `hil.py run --board h723 --suite recovery --only qual`, and a Pico reboot (P1 again) while the H723 keeps its uptime. |
| P4 | Tools | `hil.py run --board h723 --suite recovery`; fix, push and rerun until it passes. |
| P5 | Tools | `hil.py run --board h723 --suite bare`, `hil.py review`; restore A, layout, params and disarm, and compare with the starting state. |
| P6 | Tools | Hardware log rows, checklist entries, numbers in the PR description, pushed to the branch. |
| Optional | By hand | One real USB power cut during an install, for the brown-out case. |

The session stops and asks before anything by hand, never writes option
bytes, drives no H723 output pins, and on anything unexpected leaves the
board as it is and asks.

Still manual after M9c, kept in the hardware checklist: a real power cut
during an install, standalone BOOT0 recovery, the loader checks only the
bench shows (ECC guard, hardware CRC, erase timing, DWT, NOR at 21.3 MHz),
the rest of the M7 leftovers, and the deferred second flash variant,
blank-NOR first format and hardware-IWDG boot.
