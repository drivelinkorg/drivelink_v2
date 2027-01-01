# Bench library

The Python package `bench`, shared by the smoke and bench scripts in
[host/test](../README.md), the [HIL suite](../hil/README.md) and
`tools/hil.py`. Scripts in `host/test` import it directly.

## Modules

| Module | Contract |
|---|---|
| `cli` | `Device` runs the shipped CLI ([CLI calls](#cli-calls)) |
| `boards` | One adapter for each main board ([Board adapters](#board-adapters)) |
| `auxes` | One adapter for each aux that the runner takes into a run: its images, its writer and the check of its boot line ([Board adapters](#board-adapters)) |
| `aux_boot` | Reads the F411's `aux boot` line: board, bus, session, version, build ID and the bootloader's handoff |
| `groups` | The [groups](../hil/README.md#markers-and-deferral) of the cases, with one line each |
| `ledger` | Reads, checks and updates the [coverage ledger](../hil/README.md#coverage-ledger) |
| `endpoints` | Endpoint names, port lookup and vdev detection ([Endpoints](#endpoints)) |
| `wait` | `wait_until` returns the first truthy value from a predicate; an expired poll raises with the supplied label. `sustained` and `wait_watchdog` build on it |
| `feed` | `CommandFeed` tracks the time between the commands of a test's loop. If the board disarms after more than the watchdog's 1 s without a command, a failure in the loop becomes `Disarmed`, with the disarm reason, that time and the first error. Another failure keeps its own error, with a disarm as a note |
| `vdev` | `Vdev` starts an isolated process and returns its TCP or PTY endpoint after READY. `restart` uses the same state directory with the supplied launch flags. Leaving the context stops the child and releases any state directory it created |
| `documented` | `documented_inventory(kind)`: the board of the [template](../../../docs/bench.example.toml) as a bare one with every role in place, also the commented ones. The HIL suite takes vdev's pins and pools from it |
| `scenario` | Sends an action to a running vdev through its scenario file ([Scenarios](#scenarios)) |
| `layout` | Snapshot, layout guard and recovery ([Layout guard](#layout-guard)) |
| `ota_return` | `bring_back` returns a board that an OTA campaign left partway to its confirmed baseline and slot, for `ota_smoke.py` after a failure and for the runner's restore. It refuses an image or slot that isn't of the campaign |
| `watchdog` | Watchdog resets and their cause: `Uptime` finds one reset and a steady board after it, `require_record` checks the task and image of a crash record, `loop_attribution` is the case that stalls one loop |
| `safety` | Read-only preflight and layout checks shared by the runner and pytest: board identity, a clean, disarmed, loops-only device with idle groups, capture and OTA, and snapshots |
| `console` | `open_console` sets DTR and RTS inactive before opening (used for the aux devkit console). `capture` closes the console before returning decoded text; it stops at the duration or event, and optionally streams the original bytes to a new file |
| `uart_hil` | `open_ready` opens the standalone UART HIL app and verifies its readiness ping |
| `stacks` | `parse` keeps each task's minimum free bytes across all stack marks. `require_free` requires more than 1,024 bytes by default and identifies missing or low tasks. `require_baseline` compares with a stored baseline |
| `evidence` | `write_json` writes UTF-8 to a temporary file beside the destination and replaces the destination on success. `read_json` reads the complete report |
| `inventory`, `lock` | Which board and harness a run may use, and exclusive access to it ([Inventory and locks](#inventory-and-locks)) |
| `swd`, `swd_dump` | ST-Link access to the STM32 boards, and what it reads from one that stopped answering ([ST-Link](#st-link)) |
| `confirm` | The stored wiring confirmations: `question` gives what a dialog shows, `confirm` stores the user's yes, `refresh` returns those that hold now and ends the others, `still_confirmed` is the check during a run |
| `wiring` | The other end of each line of a harness: the fixture's pin or the aux's |
| `fixture` | Fixture client ([Fixture](#fixture)) |
| `h723_led` | Pure decoder for an H723 LED trace: heartbeat (120 ms per second), N-blink hold codes, install (400/100 ms), rollback (100/400 ms) and DFU arming (50/50 ms), each with its start on the fixture clock. `decode_groups` reads the self-test's reports of digit groups, `find` returns the first segment of a kind and `summary` prints a trace for evidence |
| `h723_pins` | WeAct MiniSTM32H723 pin codes and usable timer, encoder and bus lookups (`timer_for`, `pwm_timer`, `encoder_timer`, `bus_unit`), matching `hwcaps` and the vendor pin data |
| `h723_recovery` | The H723 loader's recovery cases as plain functions on a `Rig` (device, fixture, DFU writer, OTA update, evidence), so the HIL tests and the offline fakes in `tools/tests/hil/` share them. Each case leaves image A running confirmed |

Only physical aux console capture and USB port discovery require pyserial.

## CLI calls

- `Device` runs the CLI in UTF-8 and defaults to a 30 s timeout.
- On a serial endpoint `cmd-send` and `sub-stream` run with a request timeout of
  300 ms. The library then repeats a lost read within the 1 s command watchdog;
  the CLI's default timeout is 1.5 s (hw_tests/D-58).
- `frames` unwraps NDJSON; `run_json` returns the envelopes.
- `CliError` retains the command, exit code, envelope and stderr tail.
- `connect` retries only exit codes 3 and 4 and the device-reboot error on
  exit 6.
- `reboot` optionally saves, issues REBOOT once and polls INFO by default. OTA
  selects `ota-status`.
- `outcome` returns the exit code and envelope of a command that may be refused
  (exit 0 or 5), retrying only rejections that guarantee no effect.

**Retries and timing**, for every script:

- Treat a timed-out mutation or malformed response as an uncertain outcome.
  Automatic retries are limited to explicit rejections that guarantee the
  request had no effect.
- A readiness poll repeats only a read.
- Use device timestamps and loop counters for timing assertions. Host
  timestamps bound waits.

## Scenarios

[vdev's scenario controls](../../vdev/README.md#scenario-controls) are driven in one of two ways.

| Call | Reads the answer from | For |
|---|---|---|
| `Vdev.scenario(path, sequence, action)` | vdev's output | A vdev that the test started; the test counts the sequence |
| `scenario.send(path, action, timeout=10)` | `PATH.answer` | Any vdev, also one that a debugger started |

- `send` returns vdev's answer line. It raises `ScenarioRefused` with vdev's reason, or
  `ScenarioTimeout` when no answer comes: no vdev reads the file, or a debugger holds it,
  which may then still run the action. An action that vdev would ignore without an
  answer (empty, more than one line, too long) is a `ValueError`.
- Its sequence is the clock in ms, always above the last one it sent. After it, a small
  sequence of `Vdev.scenario` is ignored by the same vdev.
- It removes the scenario file in every case, so the next vdev on that path doesn't run
  an old action. Only one sender may use a file at a time.
- Both use `publish`, which replaces the file in one step and tries again while Windows
  denies it because another program has the file open.

## Board adapters

`boards.adapter(kind)` returns what the cases, `conftest.py` and `tools/hil.py` need to
know about a main board (hw_tests/D-21). In a case it is `bench.board`.

| Members | Used for |
|---|---|
| `capabilities` | Which cases run on it. `CAPABILITIES` describes each one |
| `identity`, `raw_baud`, `keeps_port`, `raw_args()` | How the raw smokes in `firmware/test/uart_comm/` reach the board (its port, or the USB serial number where the port goes away at a reboot) and GET_INFO's MCU, cores, board, transport and image, which they check |
| `crash_records`, `crash_args()` | What the crash record holds after a BenchCrash and after a watchdog reset, for `smoke_safety_firmware.py --bench` |
| `device()` | The CLI on the board: `Device` on the S3's UART, `CdcDevice` on the H723's USB port |
| `images`, `recovery_images`, `pools` | The runner's images and their builds; the images that only the H723's recovery cases flash; the pins a pool case may draw from |
| `module_pins()`, `module_units()`, `refused_gpio` | Which pins and units serve a module type, for the pin and bus cases and the GPIO conformance; a pin that SET refuses |
| `vdev_board`, `vdev_uart_pins` | vdev's `--board` for this main, and the pins of its UART link if the HIL suite runs vdev on that |
| `lock_env`, `stack_baseline`, `stack_images`, `conformance_target`, `fixture_capabilities` | Names and data of the board |
| `build()`, `build_ota_candidate()`, `flash()`, `artifacts()`, `check_artifacts()`, `reach_for_restore()` | The runner's part: images into the run folder, the writer, the files that a recovery needs, and reaching a board that doesn't answer |
| The flags with a default in `Board` | How the board differs, each with its reason |

`PAIRS` lists the mains with an aux and a bus that are targets of the runner (hw_tests/D-19). `auxes.aux_adapter(kind)` gives the
aux's side: `locate()`, `build()`, `write()`, `reset()`, `read_boot()` and `check_boot()`. An `AuxImage` names the files that were
written, with their digests, and what the boot line has to say. **A new aux** adds a class to `AUXES`, its pairs, and its names in `lock.py`.

**A new main** adds a class to `ADAPTERS`, its inventory entry and its lock and recovery names in
`lock.py`. It then gets every shared case. Give those it can't pass yet a gap in the ledger.
The bench scripts outside the runner (`aux_hil_bench.py`, `pin_drive_bench.py`) and
the inventory loader still know the boards by name.

## Endpoints

- `as_endpoint` prefixes a bare port with `serial://`.
- `is_vdev` reads the firmware marker, which also identifies a serial PTY.
- `find_port` looks up a USB serial number via pyserial, optionally scoped to a
  VID/PID. It returns the unique port or `None` and raises on ambiguity.
- `CdcDevice` resolves the port again on each request, so the H723 can reappear
  on another port after reboot.

## Layout guard

`preflight` captures the device ID, original instances and values.
`preserve_layout` restores them.

- **Before entering**, record temporary modules as `(type, label)` pairs. Use
  `extra_refs` for settings on original instances and `pending_refs` for values
  that require a reboot.
- **Restore** disarms the device, discards pending changes, removes temporary
  modules and verifies pending state before SAVE. It reboots and verifies the
  original layout, settings and disarmed state.
- **Placement.** Use the guard around the stimulus so cleanup runs before the
  original failure propagates.
- **Recovery record.** For a physical serial target, the guard writes a new
  record before mutation and retains it until verification passes. The default
  path is `build/bench-recovery-<device-id>.json`. An existing record blocks
  another run at that path. A vdev can use the same guard without a record.
- **To recover** the recorded device, follow the printed
  `aux_bus_bench.py --restore` command. It names the board with
  `Device.restore_target`: the endpoint, or for an H723 `--main h723` with its
  inventory entry, since its port may be unknown or change.

Before a run that drives pins, follow the [approvals](../../../docs/bench.md#approvals).

## Inventory and locks

`load_inventory(path, board)` gives the bench as one main has it: its identity, flash method, port, pins and
equipment, and in `harness.aux` its lines to each aux of the wired harness. `auxes` has every aux of the file, an
F411 or an S3 aux, by its entry. `read_bench(path)` is the whole file with every harness. See the
[template](../../../docs/bench.example.toml). Without a path they read `inventory_path()`:
the configured inventory, else `bench.local.toml` at the repository root.

- **Pins.** `[boards.<main>.harness]` holds the loose pins, `[harness.<name>.<main>]` the lines of one harness.
  `Inventory.harness` has the loose pins without those of the wired harness, and that harness's lines and name. So
  `unattended_pin_reasons`, `pool_reasons` and `wired_pin_reasons` refuse a wired pin (hw_tests/D-53, hw_tests/D-87).
- **Tags** `fixture` and `aux-pair` follow from the wired harness.
- **Hash.** Its SHA-256 covers `[bench]`, the board's entry, the wired harness that holds the board with the entries of
  its other boards, and `[fixture]` if that harness uses it. Notes stay out.
- **S3** is the default without `board`.
- **WeAct H723** has its own bare equipment flags, and a USB serial matching its
  complete device UID.
- **`f411`** (the Black Pill aux) is the same as the WeAct, with its own USB ID,
  an optional `dfu_serial` and bare, unpowered equipment. The HIL runner takes
  it only as the aux of a pair.

`list_boards(path)` returns every board of the inventory, the aux and the fixture
included, with its kind, port and `note`.

**Wiring confirmations** (`confirm`, [rules](../../../docs/bench.md#wiring-confirmation)) are files beside the shared
`bench.lock`, one for each harness. Their digest covers the harness's lines, the identity, loose pins and equipment of
its boards and the fixture's identity. `refresh` is the only reader that decides whether one holds, and it ends the
others for good; `held_by` does that for one main. Every change of the files is under one guard.

`board_lock_path` resolves a board's lock across worktrees, independent of the
inventory label. It refuses an override that names another board's lock or
`fixture.lock`.

| Resource | Lock |
|---|---|
| S3 | `bench.lock` |
| WeAct H723 | `bench-h723.lock` |
| Black Pill F411 | `bench-f411.lock`, in a run of a pair after the main's lock and with its token |
| Fixture | `fixture.lock`, taken after the board lock |
| Wired aux bench cases | `bench-aux-peer.lock`, taken after the main's lock |

- `BenchLock` takes over only provably stale owners.
- Each recovery record blocks its own board. `main_board_lock(kind)` takes
  the lock and checks that record.

## Fixture

`FixtureClient` speaks Fixture Protocol v4
([protocol](../../../fixture/docs/protocol.md): COBS and CRC-16/CCITT-FALSE
over USB CDC). It refuses any `proto_ver` other than 4 and a mismatched
`board_id`.

| Group | Calls |
|---|---|
| Session | `hello`, `self_qual`, `get_clock`, `verify_host_clock`, `reboot_to_bootsel` |
| Reset and LED | `reset_target`, `timed_reset_pulse`, `led_trace` |
| GPIO | `gpio_config`, `gpio_read`, `gpio_write` |
| Quadrature | `quad_start`, `quad_stop`, `quad_status`, `quad_glitch`; start and glitch are muxed by `target_id` |
| Capture | `capture_start`, `capture_stop`, `capture_read` |

It reassembles the `0x81` `BULK_EDGE_STREAM` into 64-bit ticks, separately for
the S3 (`pio0`, channels 0 to 3) and the H723 (`pio2`, channels 4 to 7). The
reversal, DISARM and watchdog reducers run on the host.

**Streamed captures**

- `capture_stop()` requires final frames, matching edge counts and final pin
  levels, and zero overflow or bulk losses. The counts include edges already
  drained by the host and summary intervals returned by
  `capture_read(reset_summary=True)`.
- `capture_stop()` or `capture_read()` after the 70 s acquisition expiry clears
  active capture state before raising
  `FixtureError(ERR_BAD_ARG|ERR_BUSY)`, so session teardown and subsequent
  captures stay clean.

**Cleanup.** Use `stop_signals()` before restoring target pin configuration in
test cleanup. It attempts both outstanding stops and drops DTR on a stop
failure to invoke the fixture's session teardown.

**Physical resets.** Use `open_fixture_for_reset(inventory, board)` and the
reset target that the wired harness declares (`main`, or `h723`).

- The context holds the target's board lock (`bench.lock`, or `bench-h723.lock`
  for the WeAct) before `fixture.lock` and verifies the Pico identity.
- Check the board identity and harness wiring under the board lock before
  inducing a stall that requires reset.

**Metrology**

- Use completed captures with intact final markers. A streamed stop fails if any
  channel has detectable loss or an incomplete trace.
- Pass explicit observation bounds to the safety reducers.
- DISARM reply bounds must be mapped into capture ticks with measured
  uncertainty.
- Watchdog shutdown needs an independent cutoff and at least 200 ms of later
  capture.
- Apply the checks to each output required by the bench case.

## ST-Link

`open_probe(kind, inventory=...)` yields the `Probe` of the inventory's `h723` or `f411`
board, through STM32CubeProgrammer. The rules for its use are in the
[bench guide](../../../docs/bench.md#st-link).

- **Finding the board.** Probes are numbered by their position on USB, and the clones share a
  serial number. The search reads the chip's device ID and unique ID behind each one.
  `ProbeNotFound` says what each probe reached.
- **Locks.** The search holds the H723's and the F411's locks, the context afterwards the
  board's own. A lock that the caller or its runner already holds is used and kept.
- **Refusals** raise `SwdRefused` before the programmer starts: a declared motor or driver
  supply without `allow_powered`, a file that isn't a `.bin` (other formats bring their own
  addresses), a write outside the flash (one exception: the H723's boot record page), an erase of all sectors, and every programmer command that isn't on the short
  list in `_check_actions`. Option bytes, read protection and mass erase are not on it.
- **Reads.** Now and then a read comes back shifted, so `read_blocks` and `read_words` return
  only what two reads agree on. They don't halt the core. `core_registers` does, briefly.
- **Writes.** `program` reads the unique ID again, then writes, verifies and resets in one
  connection. The reset is a software reset.
- **`swd_dump`:** `take_dump` reads fault registers, reset flags and the H723's boot record, and
  halts the core last. A part that fails is listed under `problems`. The layout follows
  `HandoffBlock` in the firmware; a test compares the two.

`tests/fake_swd.py` stands in for the programmer in every offline test.

## Tests

CTest runs the offline tests as `host-bench-lib`. By hand, from `host/test`:

```sh
python -m unittest discover -s bench/tests -t .
```
