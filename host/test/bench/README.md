# Bench library

Import `bench` from smoke scripts under `host/test`. They run directly with
Python. CTest runs the offline library tests as `host-bench-lib`, or run
`python -m unittest discover -s bench/tests -t .` from `host/test`.

| Module | Contract |
|---|---|
| `cli` | `Device` runs the shipped CLI in UTF-8 and defaults to a 30 s timeout. `frames` unwraps NDJSON and `run_json` returns the envelopes. `CliError` retains the command, exit code, envelope and stderr tail. `connect` retries only exit codes 3 and 4 and the device-reboot error on exit 6. `reboot` optionally saves, issues REBOOT once and polls INFO by default. `outcome` returns the exit code and envelope of a command that may be refused (exit 0 or 5), retrying only rejections that guarantee no effect. OTA selects `ota-status`. |
| `endpoints` | `as_endpoint` prefixes a bare port with `serial://`. `is_vdev` reads the firmware marker, which also identifies a serial PTY. `find_port` looks up a USB serial number via pyserial, optionally scoped to a VID/PID. It returns the unique port or `None` and raises on ambiguity. `CdcDevice` resolves the port again on each request so the H723 can reappear on another port after reboot. |
| `wait` | `wait_until` returns the first truthy value from a predicate. An expired poll raises with the supplied label. |
| `vdev` | `Vdev` starts an isolated process and returns its TCP or PTY endpoint after READY. `restart` uses the same state directory with the supplied launch flags. Leaving the context stops the child and releases any state directory it created. |
| `layout` | `preflight` captures the device ID, original instances and values. Record temporary modules as `(type, label)` pairs before entering `preserve_layout`. Use `extra_refs` for settings on original instances and `pending_refs` for values that require a reboot. Restore disarms the device, discards pending changes, removes temporary modules and verifies pending state before SAVE. It reboots and verifies the original layout, settings and disarmed state. |
| `console` | `open_console` sets DTR and RTS inactive before opening (used for the aux devkit console). `capture` closes the console before returning decoded text. It stops at the duration or event, and optionally streams the original bytes to a new file. Only physical aux console capture and USB port discovery require pyserial. |
| `stacks` | `parse` keeps each task's minimum free bytes across all stack marks. `require_free` requires more than 1,024 bytes by default and identifies missing or low tasks. |
| `evidence` | `write_json` writes UTF-8 to a temporary file beside the destination and replaces the destination on success. `read_json` reads the complete report. |
| `fixture` | `FixtureClient` speaks Fixture Protocol v4 (`fixture/docs/protocol.md`, COBS + CRC-16/CCITT-FALSE over USB CDC), demuxes and reassembles `0x81` `BULK_EDGE_STREAM` into 64-bit ticks across S3 (`pio0`, channels `0..3`) and H723 (`pio2`, channels `4..7`), muxes `quad_start`/`quad_glitch` by `target_id`, refuses any `proto_ver != 4` or mismatched `board_id`, and exposes `hello`, `reset_target`, `timed_reset_pulse`, `led_trace`, `self_qual`, `reboot_to_bootsel`, `get_clock`, `gpio_config/read/write`, `quad_start/stop/status/glitch`, `capture_start/stop/read`, plus `verify_host_clock` and host-side reversal/DISARM/watchdog reduction helpers. |
| `h723_led` | Pure decoder for an H723 LED trace: heartbeat (120 ms per second), N-blink hold codes, install (400/100 ms), rollback (100/400 ms) and DFU arming (50/50 ms), each with its start on the fixture clock. `find` returns the first segment of a kind and `summary` prints a trace for evidence. |
| `h723_pins` | WeAct MiniSTM32H723 STM32 pin codes and usable timer/encoder lookups (`timer_for`, `pwm_timer`, `encoder_timer`) matching `hwcaps` and the vendor pin data. |
| `h723_recovery` | The M9c recovery cases as plain functions on a `Rig` (device, fixture, DFU writer, OTA update, evidence), so the HIL tests and the offline fakes in `tools/tests/hil/` share them. Each case leaves image A running confirmed. |
| `inventory` | `load_inventory(path, board)` validates the main-board identity, flash method, port, harness (`roles` and optional `fixture_roles`) and equipment. Its SHA-256 covers only the selected board's effective inventory: the S3 with the shared tables, or the WeAct with `[bench]` and its own entry. Omitting `board` selects the S3, including old `[boards.main]` inventories. The WeAct has its own bare equipment flags and USB serial matching its complete device UID. An `f411` entry (the Black Pill aux skeleton) is the same, with its own USB ID, an optional `dfu_serial` and bare, unpowered equipment; the HIL runner refuses it. See the [template](../../../docs/bench.example.toml). |
| `lock` | `board_lock_path` resolves `bench.lock` for S3, `bench-h723.lock` for the WeAct and `bench-f411.lock` for the Black Pill across worktrees, independent of the inventory label. It refuses an override that names another board's lock or `fixture.lock`. `BenchLock` takes over only provably stale owners. S3 fixture runs take `fixture.lock` after the board lock. Wired aux bench cases use `bench-aux-peer.lock`. Each main-board recovery record blocks its own resource. |

For a streamed capture, `capture_stop()` requires final frames, matching
edge counts and final pin levels, and zero overflow or bulk losses. The
counts include edges already drained by the host and summary intervals
returned by `capture_read(reset_summary=True)`. Calling `capture_stop()` or
`capture_read()` after the 70 s acquisition expiry clears active capture state
before raising `FixtureError(ERR_BAD_ARG|ERR_BUSY)` so session teardown and
subsequent captures stay clean.
Use `stop_signals()` before restoring target pin configuration in test
cleanup. It attempts both outstanding stops and drops DTR on a stop failure
to invoke the fixture's session teardown.

For physical fixture resets, use `open_fixture_for_reset(inventory, board)` and the declared reset target (`main`, `aux`, or `h723` from `[boards.<h723>.fixture]`). The context holds the target's board lock (`bench.lock`, or `bench-h723.lock` for the WeAct) before `fixture.lock` and verifies the Pico identity. The board identity and harness wiring must be checked under the board lock before inducing a stall that requires reset.

Use completed captures with intact final markers for metrology. A streamed stop fails if any channel has detectable loss or an incomplete trace. Pass explicit observation bounds to the safety reducers. DISARM reply bounds must be mapped into capture ticks with measured uncertainty. Watchdog shutdown needs an independent cutoff and at least 200 ms of later capture. Apply the checks to each output required by the bench case.

Treat a timed-out mutation or malformed response as an uncertain outcome.
Automatic retries are limited to explicit rejections that guarantee the request
had no effect. A readiness poll repeats only a read. Use device timestamps and
loop counters for timing assertions. Host timestamps bound waits.

Use the layout guard around the stimulus so cleanup runs before the original
failure propagates. For a physical serial target, the guard writes a new
recovery record before mutation and retains it until verification passes.
The default path is `build/bench-recovery-<device-id>.json`. A vdev can use
the same guard without a record. An existing record blocks another run at
that path. Follow the printed `aux_bus_bench.py --restore` command to recover
the recorded device. For pin approval, follow the [bench instructions](../../../docs/bench.md).
