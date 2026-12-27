# Current hardware testing architecture

Facts at revision `d5d388d0`. Evidence labels and finding IDs (`HWT-nn`) are
explained in the [README](README.md). Unless marked otherwise, statements here
are **verified** by reading the source.

## The bench

| Element | Role | Link to the PC |
|---|---|---|
| ESP32-S3 devkit | Main controller (`kind` absent or `esp32s3`) | CH343 UART; native USB for JTAG |
| WeAct MiniSTM32H723 | Main controller (`kind = "h723"`) | USB CDC; ROM USB DFU |
| ESP32-S3 devkit (second) | Aux controller | CH343 UART (console and flash) |
| WeAct Black Pill STM32F411 | Aux controller (`kind = "f411"`) | USB CDC console; ROM USB DFU |
| RP2350 Pico 2 | HIL fixture, Fixture Protocol v4 | USB CDC |
| ST-Link V2 (clone) | Used by hand and by `pin_drive_bench.py` only | USB |

- **One fixture serves both mains.** It has separate signal and reset lines for
  the S3 and the H723, but one client and one `fixture.lock`.
- **The aux harness** is wired to the H723 today. The S3 main and the F411 were
  unplugged at the last recorded bench state (2026-12-26 and 2026-12-27, from
  the inventory notes).
- **Inventory:** a TOML file outside the checkout
  ([example](../../docs/bench.example.toml), loader
  [inventory.py](../../host/test/bench/inventory.py)). It holds board
  identities, ports by USB serial, pin roles, unconnected pins, equipment tags,
  supply state and the fixture binding. It has no field for a debug probe.

## Layers

```
execution   hil.py CLI | direct pytest | bench scripts by hand | GUI/ROS checks by hand
                 |             |                |
runner      tools/hil.py: select, build, flash, group, rerun, restore, report, log
                 |             |                |
cases       host/test/hil/test_*.py (pytest)    aux_hil_bench.py, pin_drive_bench.py,
                 |  wraps                       h723_uart_bench.py, aux_bus_bench.py
            *_smoke.py, firmware/test/uart_comm/smoke_*.py, bench/h723_recovery.py
                 |
library     host/test/bench/: cli, inventory, lock, safety, layout, fixture, stacks, uart_hil
                 |
tools       drivelink-cli, tools/bench_fw.py, STM32_Programmer_CLI, esptool, tools/jtag.py
```

| Layer | Where | Notes |
|---|---|---|
| Runner | [tools/hil.py](../../tools/hil.py) (1506 lines) | `run`, `status`, `lock`, `unlock`, `recover`, `review`, `log`, `affected`, `release-check` |
| pytest harness | [host/test/hil/conftest.py](../../host/test/hil/conftest.py) | `@pytest.mark.hil(needs, image, drives, checklist, targets, pool, boards)`; per-case guard; deferral |
| Bench library | [host/test/bench/](../../host/test/bench/README.md) | Shared by the runner, the harness and most scripts |
| Flashing | [tools/bench_fw.py](../../tools/bench_fw.py) (1529 lines) | S3 by esptool, H723 by OTA or DFU, F411 by DFU, fixture by picotool |
| Wired aux harness | [aux_hil_bench.py](../../host/test/aux_hil_bench.py) (1776 lines) | Its own case table, report schema, prompts and recovery file |
| Deferred checks | [plans/hardware-checks](../hardware-checks/README.md) | 51 open files, `tools/hwchecks.py list` |
| Run log | [plans/hardware-log.md](../hardware-log.md) | One row per run |

## Suites and boards

The runner drives the S3 and the H723. It refuses the F411
(`selected_kind`, `tools/hil.py:528`).

| Suite | S3 cases | H723 cases |
|---|---|---|
| `bare` | Normal image, bare | CDC, time ×2, stack, pinless conformance, 2 pin cases |
| `bare-bench` | `bare` plus the `bench` image cases | Same as `bare` (no `bench` image) |
| `fixture` | 9 measured cases | 9 measured cases, with `--confirm-pins` |
| `nightly` | All images, then every normal case again on `generic` | `bare` plus `fixture` |
| `recovery` | – | `bare` plus 11 fixture-driven recovery cases |
| `nightly-recovery` | Refused | All of the above |
| `aux-pair` | Empty (`SUITES`, `tools/hil.py:53`) | Empty |

- **Build variants on the S3:** `normal` and `bench` on `esp32s3-r8-xip`,
  `hil-app` (a separate UART test app) and `generic` (the normal firmware on
  the generic image).
- **H723 variants:** the runner builds only `normal`, plus `variant`, `fault`
  and `hang` for the recovery suites. The `crash`, `starve`, `late-start`,
  `tim5-stall` and `selftest` images exist but are run by hand
  ([bench.md](../../docs/bench.md#startup-test-images)).
- **Direct pytest** runs the same cases without the runner's build, flash,
  rerun and restore.

## One runner run

1. **Select** by suite, by `--only`, or by changed paths (`--affected`,
   `select_affected`, `tools/hil.py:207`).
2. **Lock** the board, then the fixture when needed. Refuse if a recovery
   record is present.
3. **Host build** (`--build-host`, optional): the whole `host-win` check, with
   the lock held.
4. **Preflight:** port, identity, clean, disarmed, OTA idle and confirmed; save
   a layout snapshot.
5. **Build** every image, then flash per image group.
6. **pytest** per group (30 min limit; 3 h for the recovery group). Before and
   after each case `verify_hardware_case` checks identity, ELF hash, slot,
   status and the saved layout.
7. **Rerun** each failed case once, in its own pytest session.
8. **Restore** the normal image and the layout, verify, delete the recovery
   record.
9. **Report:** `report.json`, `runner.log`, JUnit, CLI transcript and per-case
   evidence in a run folder; `review` and `log` read it.

An interrupted run leaves a recovery record. The next run refuses until
`hil.py recover RUN` succeeds.

## Locks

| Lock | Holder |
|---|---|
| `bench.lock` | S3 runs and flashes |
| `bench-h723.lock` | H723 runs and flashes |
| `bench-f411.lock` | `bench_fw.py f411` |
| `bench-aux-peer.lock` | Wired aux cases |
| `fixture.lock` | Fixture runs and flashes, after the board lock |

S3 and H723 runs can overlap when neither needs the fixture. The exception is
`aux_hil_bench.py --main h723`, which takes the S3's lock instead of the H723's
(HWT-07).

## Safety and approval model

| Situation | Approval today | Source |
|---|---|---|
| Runner drives inventory-declared unconnected pins; clean, disarmed, driver supply and motor off, lock held | Standing | [HIL pin approval](../../docs/bench.md#hil-pin-approval) |
| Qualified wired S3 fixture harness, through the runner | Runs without asking; the wording is ambiguous | Open report [#433](https://github.com/drivelinkorg/drivelink_v2/issues/433) |
| Measured H723 fixture cases | Per run, `--confirm-pins` | multi_controller/D-55 and bench.md |
| H723 NRST and LED through the fixture | Terms of the recovery cases | bench.md |
| Direct pin tests, wired aux harness, direct resets, `GPIO0` | Per run | bench.md |
| S3 EN pulse | Standing only after an intentional `bench-stall` | bench.md |
| Option-byte writes | Always explicit | multi_controller/D-77 |
| Agent sessions | Must also ask before each step that flashes, drives pins, wires or resets, unless a standing approval covers that step | [bench-run skill](../../.claude/skills/bench-run/SKILL.md) |

## What starts hardware runs

| Trigger | State |
|---|---|
| By hand or by an agent, `hil.py run` | The main path. 149 retained runner reports |
| By hand, bench scripts | Second path. 119 retained `aux_hil_bench` reports |
| Private repository `drivelinkorg/drivelink-hil-ops`, scheduled | Enabled; S3 only ([execution-workflow-audit](execution-workflow-audit.md)) |
| Same workflow, manual dispatch | Unused since 2026-12-08 |
| Public CI | Never touches hardware. `hil-unit` tests the harness offline, `host-hil-vdev-*` runs the shared cases against vdev |
| VS Code tasks | S3 flash, JTAG and CLI info/status only. None for HIL |

## Software-only layers beside it

These are not hardware tests, but they decide how much each hardware case adds
([redundancy-audit](redundancy-audit.md)).

- **Native firmware tests** (`firmware/test/native`, `aux_controller/test/native`):
  real core, safety, link engines, module logic and register-level driver logic
  against fake peripherals.
- **vdev** ([host/vdev](../../host/vdev/README.md)): the real core with mock modules
  over TCP, a simulated I2C bus and an aux model. 10 of the bench case functions also
  run on it with the same body.
- **Script unit tests:** `host/test/test_*_bench.py`, `tools/tests/hil`,
  `host/test/hil/tests`, `host/test/bench/tests` test the harness itself.
