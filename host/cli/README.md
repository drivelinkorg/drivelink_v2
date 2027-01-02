# drivelink-cli

Generic command-line client over [libdrivelink](../libdrivelink/README.md).
`drivelink-cli --help` is the command and argument inventory and does not open a
port. This README covers the contracts `--help` does not state.

## Invocation

```sh
drivelink-cli --endpoint tcp://127.0.0.1:8765 --json types
drivelink-cli --endpoint serial://COM3 set 112:0:1=0.2
drivelink-cli --endpoint tcp://127.0.0.1:8765 action 112:0:768 0.5
```

- **Global options** precede the command: `--endpoint tcp://HOST:PORT|serial://PORT`,
  `--baud` (default `auto`, or a fixed rate in `9600..4000000`), `--timeout-ms`
  (default 1500), `--json`, and the agent options in
  [Through an agent](#through-an-agent).
- **A REF** is `TYPE:INSTANCE:ITEM`; IDs accept decimal or `0x` hexadecimal. The
  numeric IDs in examples are mock-module values; discover real ones with
  `types`, `items TYPE`, `enums TYPE ITEM` and `codes`. `get`, `get-pending` and
  `set` accept several REFs in one batch.
- **Values** are parsed with the item's device descriptor: `true`/`false`,
  integers, floats or enum names. NaN and infinity are rejected. GET and SET
  print raw slot bits and typed values.
- **Actions.** `action REF [ARG...] [--blob HEX]` takes descriptor-typed scalar
  arguments and up to 512 blob bytes.
- **Version check.** Every connection reads INFO and checks core v15 before the
  requested command runs, so a mismatched device fails before any mutation
  (`incompatible core protocol v14; expected v15`, exit 6). [`disarm`](#disarm) is
  the exception. The message of a newer device says to update DriveLink first.
- **Older devices.** A device with core v12 (firmware v0.2.0 to v0.3.2) takes `info`, the `ota-` commands, `disarm` and
  `reboot`, and nothing else ([OTA](#ota)). `info` then has `update_only` in its JSON, and what v12 doesn't report is empty or zero.

## Output and exit codes

- **Readable** key/value text is the default.
- **`--json`**: stdout holds only `{"ok":true,"data":...}` or
  `{"ok":false,"error":...,"exit_code":...,"result":...,"detail":...}`.
- **Diag records.** Either envelope adds `"diag"`, a list of up to 32 diag
  records in the `events` format, when the device sent any while the command
  ran. A command that the device refused or that timed out waits 250 ms first,
  because a record may follow its reply by up to `diag.poll_ms`. A failed `save`
  thus names the `core.NvsWriteFailed` error, namespace and operation. Readable
  mode prints them on stderr as `diag:` lines.
- **Watch commands** (`status`, `events`, `sub-stream`) print one envelope per
  line (NDJSON). `events` started while the device boots also prints the Boot event
  and the records behind it: a Boot event that meets its opening GET_INFO doesn't end
  it, as it does any other command (exit 6), unless the device keeps booting. On a
  serial link give a fixed `--baud`: the search for the rate discards what arrives.
- **CSV.** `sub-csv` and `capture-read --csv` print CSV to stdout; omit `--json`
  for them.
- **Progress.** `ota-upload`, `aux-update` and `aux-recover` report it on stderr.

| Exit | Meaning |
|---|---|
| 0 | Success |
| 1 | Internal failure |
| 2 | Usage or value error |
| 3 | Connection |
| 4 | Timeout |
| 5 | Device or agent rejection (`result`, `detail` set) |
| 6 | Malformed or incompatible protocol, or a cancelled operation |

**Unknown outcome.** When a write was sent and may have taken effect (a lost or
malformed reply, a lost connection), the JSON error envelope also has
`"outcome_unknown": true`. Other errors omit it. A `config` command that got as
far as a result always has it, true or false.

**`app`** has its own failures: no device is involved, so the JSON error envelope has `code`, the stable name of the
[update library](../update/README.md)'s error, and `next`, what to do, in place of `result` and `detail`. Exit 1 is the disk, 3 the network or the
server, 5 an open DriveLink window (`in_use`) or the setup (`setup`, also for a copy that no setup installed), and 6 a list or a file that isn't
right (such as `signature`) or Ctrl+C.

## Writes

- **No write is retried**, except that [`disarm`](#disarm) is repeated while it
  finds the serial rate, and that `ota-upload` resends identical WRITE
  chunks at the same offset after STATUS confirms the acknowledged offset. It
  reconciles CONFIRM through STATUS and never repeats REBOOT. `aux-update` and
  `aux-recover` do the same with their WRITE, and settle BEGIN, RECOVER and
  FINISH through STATUS.
- **A write timeout** has an unknown outcome. `cmd-run` and `testgen-run` still
  attempt DISARM when an ARM reply is lost.

### `disarm`

`disarm` reaches a device that can't answer INFO, such as an ESP32-S3 whose
core 0 is stalled: the firmware serves DISARM on link RX, apart from the task
that answers everything else.

- **Nothing is read first.** DISARM is the first request on the connection. A
  device of another core version refuses it. `disarm` is then sent again in that version, if the CLI can
  [update](#ota) such a device. Otherwise the reply gives the same error as the version check (exit 6).
- **Serial rate.** With `--baud auto`, DISARM itself goes out twice at 921600 and then
  at the other rates until a device answers, for up to 5 s. The one that is
  answered has disarmed the device; `disarm` then sends it once more for the
  result. With `--baud RATE` or `tcp://` it goes out once.
- **No reply** is exit 4 with an unknown outcome: the device may still be armed.
  Run `disarm` again or cut the motor supply. Every error says whether DISARM was
  sent.
- **`--lease`** still takes the lease before DISARM, and sends no DISARM of its own
  when that fails. DISARM needs no lease, so omit it unless the command should
  also stop the holder.
- **Through an agent**, the agent must have the device online. It reads INFO when
  it opens a device, so one that it lost can't be reached until it answers INFO.

### Pending edits

- A parameter write that needs a reboot succeeds with `pending_reboot: true`.
  Layout edits (`add`, `remove`, `label`) also stay pending; `instances pending`
  shows them.
- `save` then `reboot` applies additions, removals and reboot-required settings.
- `get` shows what runs, `get-pending` what `save` writes.
- `discard` drops pending edits. `revert` restores saved live values and the
  device name, not pending edits.
- `name [TEXT]` reads or renames the device and works while armed; `name ""`
  clears it. See [System](../../docs/protocol/core.md#system-family-1) for name
  limits and persistence.

## Device information

`info` reports, besides the versions:

- the device ID (1–16 bytes, two lowercase hex digits per byte: 6 bytes on the
  ESP32-S3, 12 on the STM32H723);
- the platform identity from the [hwcaps](../../hwcaps/README.md) registry, as
  numbers: `mcu_kind`, `core_count`, `board_id`, `hwcaps_hash` and
  `link_transport`;
- the running loop IDs and flags;
- `image`, the running build's image name (empty on a build without one);
- `closed_groups`, the board's pin groups the firmware keeps closed (bit 0 octal
  PSRAM data pins, bit 1 the PSRAM chip select). `config plan` and
  `config apply` treat those pins as reserved;
- `link_trial_ms`; see
  [Serial link settings and trials](#serial-link-settings-and-trials).

Status overruns are objects with `loop_id` and `overruns`.

## Declarative configuration

Export the connected device to YAML, edit it, then validate and review the diff
before applying. Files use schema version `1` and names advertised by the
device. Input can be YAML or JSON.

```sh
drivelink-cli --endpoint serial://COM3 config schema drive.schema.json
drivelink-cli --endpoint serial://COM3 config export drive.yaml --schema ./drive.schema.json --include-device-id
drivelink-cli --endpoint serial://COM3 config validate drive.yaml
drivelink-cli --endpoint serial://COM3 config diff drive.yaml
drivelink-cli --endpoint serial://COM3 config apply drive.yaml --reboot --wait
```

**`export`** uses running values by default.

- `--pending` takes the next-boot layout and values; `--all-params` includes
  default-valued writable params.
- `--include-device-id` adds a guard against applying to a different board.
  `--force-device` overrides an ID mismatch on `diff` or `apply`.
- `--schema URI` links the YAML file to a schema for compatible editors.

**`schema`** writes a JSON Schema tied to the connected device's descriptor
hash. Generate it again after a firmware update. `--patch` makes layout sections
optional.

**Full files and patches**

- Full files require `loops` and `instances`. Apply removes unlisted loops and
  instances. Use `--patch` to keep unlisted entries.
- Renaming a label removes the old entry and creates a new one.
- Omitted params keep their values unless `--reset-defaults` is set for the
  supplied system section or declared entries.
- Review board-specific wiring and calibration when adapting a file for another
  board.

**`diff`** exits 0 for valid input, including files with changes. It lists
applicable apply guards and whether changes need a reboot.

**`apply`** needs a disarmed device, saves changes by default and verifies the
result.

- **Safe mode.** `--allow-safe-mode` opts in to applying in safe mode.
- **`--discard-pending`** discards staged edits and restores saved live values
  before planning. If planning fails after that cleanup, the earlier edits
  remain discarded and the file is unapplied.
- **Live-only apply** requires instances that were running or received a
  parameter write to be running afterward. An unrelated instance that was
  already offline can stay offline.
- **`--no-save`**: run `save` before rebooting to keep the edits.
- **`--reboot`** requests a reboot only when this apply saves a reboot-required
  change. It conflicts with `--no-save`.
- **`--wait`** reconnects to the same device and verifies the new layout and
  running states. The default reconnect window is 15,000 ms, adjustable with
  `--wait-timeout-ms N`. Verification after `--reboot --wait` checks every
  configured instance.
- **Through an agent**, use `--lease` with `config apply` to take control.
  `config diff` previews the lease guard.
- **`link.*`** uses the
  [serial link workflow](#serial-link-settings-and-trials).
  `config apply --reboot` refuses before writing if a serial link change or
  trial is pending.
- **Uncertain write.** Check `config diff` before retrying.

**`--json`.** `export` returns `data.yaml` and `data.config`, and `schema`
returns `data.schema`; supplying `FILE` also writes the document to disk. `diff`
returns `has_changes`, `reboot_required`, structured changes and `guards` in
`data`. `apply` reports SAVE and REBOOT status, rollback and verification,
including failures after SAVE.

### Plan pin and unit assignments

Mark a pin, unit or timer `auto` in a YAML or JSON input. `config plan` resolves
those fields and prints a report. Add `--output FILE` to write ordinary YAML
that `config validate`, `config diff` and `config apply` can read.

```sh
drivelink-cli config plan drive.yaml --board esp32s3_devkit
drivelink-cli --endpoint serial://COM3 config plan drive.yaml --output resolved.yaml
drivelink-cli config plan changes.yaml --board esp32s3_devkit --patch --baseline previous.yaml --expand --output resolved.yaml
```

- **Offline.** Select the main board with `planning.board` or `--board`. Declare
  any aux boards by node label under `planning.aux_boards` or repeat
  `--aux-board LABEL=BOARD` for each node. The flags take precedence offline.
- **Custom host link offline.** Use `--uart-link-pins TX,RX` on a UART board. The
  solver reserves the selected UART pins and applies the board's normal pin
  restrictions.
- **Connected** planning reads device state: it uses the pending layout and
  checks the main board and discovered registry. A supplied board must agree
  with the connected board. Declare each aux board and check the unverified
  warning before relying on the plan.
- **Baseline.** Use a full `--baseline FILE` to preserve prior assignments
  offline. Offline patches require one.
- **Reassign.** An `auto` field keeps its value from the baseline or the pending
  layout when it can. `--reassign` drops that preference and may move pins that
  are already wired. Fields without `auto` stay fixed.
- **Patches.** `--patch` writes a patch for `config apply --patch`. Add
  `--expand` to write the full merged file for ordinary apply.
- **Catalogue.** `--planning-data FILE` selects a custom version 2 planning
  catalogue. The default catalogue ships with the CLI.

The report shows allocation status, diagnostics and the resolved `auto` fields,
in a JSON envelope as `data.status`, `data.diagnostics` and `data.assignments`.

| Status | Exit | Meaning |
|---|---|---|
| `optimal` | 0 | A layout with proven minimum cost |
| `feasible` | 0 | The layout passed the checks, but the search reached its limit before proving optimality |
| `infeasible` | 2 | No layout fits; the output is untouched |
| `exhausted` | 4 | The search found no complete layout before reaching its limit; the output is untouched |

## Device settings

The system params are the items of type 0, instance 0: `items 0` lists them with
range, default and flags, and
[the system type](../../docs/protocol/types/system.md) describes them. There is
no separate settings command.

| Reference | Param | A `set` applies |
|---|---|---|
| 0:0:3 | `status.rate_hz` | at once |
| 0:0:4 | `watchdog_ms` | at once; refused while armed |
| 0:0:16 to 0:0:23 | `limits.*` | after `save` and `reboot` |
| 0:0:32 to 0:0:33 | `diag.*` | at once (0:0:34, `diag.stack_log_s`, is retired; use `task-stats`) |
| 0:0:48 to 0:0:51 | `link.baud`, `link.tx_pin`, `link.rx_pin`, `link.transport` | after `save` and `reboot` on a 30 s (baud) or 120 s (pins, transport) trial; run `link-confirm` to keep |

```sh
drivelink-cli --endpoint tcp://127.0.0.1:8765 get 0:0:16           # the limit that runs, 4
drivelink-cli --endpoint tcp://127.0.0.1:8765 set 0:0:16=6         # staged: pending_reboot true
drivelink-cli --endpoint tcp://127.0.0.1:8765 get-pending 0:0:16   # 6, what save writes
drivelink-cli --endpoint tcp://127.0.0.1:8765 save
drivelink-cli --endpoint tcp://127.0.0.1:8765 reboot
drivelink-cli --endpoint tcp://127.0.0.1:8765 get 0:0:16           # 6
```

- A value outside the range is clamped; the reply holds the value that was
  taken.
- A limit the pending layout already exceeds, or one that does not fit in RAM,
  is refused and nothing is staged.
- While a setting is staged, `arm` is refused until the reboot (or `discard`, if
  nothing was saved).
- A live value lasts until the next boot unless you `save`. `save` also writes
  every other unsaved change.
- `discard` drops what is staged but does not undo a `save`: the next boot loads
  the saved values. To go back after a `save`, `set` the old value and `save`
  again.

**Through an agent**, the same commands take `--device`. `set` needs no lease.
`save` and `reboot` are exclusive operations, so they need `--lease` whenever
another client holds the lease; it takes the lease from that client and disarms
the device.

```sh
drivelink-cli --endpoint tcp://127.0.0.1:47620 --device base set 0:0:16=6
drivelink-cli --endpoint tcp://127.0.0.1:47620 --device base --lease save
drivelink-cli --endpoint tcp://127.0.0.1:47620 --device base --lease reboot
```

### Serial link settings and trials

These settings exist on a board that offers a UART host link: the ESP32-S3 (UART
only) and the WeAct STM32H723 (USB CDC by default, or a UART on PD8 TX / PD9
RX).

| Param | Values |
|---|---|
| `link.baud` (`0:0:48`) | `115200`..`3000000`, default `921600` |
| `link.tx_pin` (`0:0:49`) | The S3's default `43` |
| `link.rx_pin` (`0:0:50`) | The S3's default `44` |
| `link.transport` (`0:0:51`) | `uart` or `usb_cdc` |

- **Defaults** are the board's, so `get-pending` shows what a reset to defaults
  would give.
- **Refusals.** A board with no UART option refuses `link.*` changes and
  `link-confirm` with `InvalidArgument/UartSettingsUnavailable` (detail 63). A
  `link.transport` the board does not offer is refused with
  `InvalidArgument/TransportUnavailable` (detail 74).
- **Trial.** A change runs on a trial after `save` and `reboot`. `reboot` stays a
  plain reboot: when a link change is pending, it prints the trial window, any
  required wire move and the exact `link-confirm` command to run after the board
  comes back.
- **State.** `info` reports `link_trial_ms` (0 when no trial is running) and
  `link_transport` (1 UART, 2 USB CDC), the link that runs. While a trial is
  active, `arm` and `ota-upload` are refused.

With the default `--baud auto`, the next invocation detects the new rate
automatically:

```sh
drivelink-cli --endpoint serial://COM3 set 0:0:48=2000000
drivelink-cli --endpoint serial://COM3 save
drivelink-cli --endpoint serial://COM3 reboot
drivelink-cli --endpoint serial://COM3 link-confirm
```

**Change of transport** (the H723). Stage `link.transport` (and on UART the pins
and rate), `save` and `reboot`. `reboot` prints a `link-confirm` command with
the new transport's port to fill in. The board answers only there, and reverts
after 120 s unless confirmed from it:

```sh
drivelink-cli --endpoint serial://COM10 set 0:0:51=uart   # PD8/PD9 at 921600 by default
drivelink-cli --endpoint serial://COM10 save
drivelink-cli --endpoint serial://COM10 reboot
drivelink-cli --endpoint serial://COM3 link-confirm        # the UART adapter's port
```

**`link-confirm`** checks the device ID, sends `LINK_CONFIRM` once and reports
`confirmed`, `reverted`, `no_trial`, `unconfirmed` or `wrong_device`. Through an
agent it is an exclusive operation (`--lease` if another client holds the
lease). An agent confirms a trial by itself when a device that it had online
before comes back with the same ID.

**Recovery**

- Resetting or power-cycling the board aborts an unconfirmed trial and restores
  the last confirmed link.
- On the H723, K1 pressed at reset and released within 1.5 s runs USB CDC for
  120 s whatever is saved (the LED blinks at 2 Hz). `link-confirm` on USB makes
  USB the confirmed link; without it the board returns to its saved link.
- If a confirmed link on an ESP32-S3 is unreachable, erase the board's NVS
  partition over USB with `esptool` (which clears all saved settings, layout and
  name) so it returns to `921600` on GPIO 43/44.
- Firmware older than core v12 ignores stored link settings and boots at
  `921600` on GPIO 43/44.

## Layout and loops

Loops are built-in type 5. `add 5 fusion` returns the allocated loop ID; use
that ID rather than assuming one. Add a module to a loop with
`add TYPE LABEL LOOP`, then `save` and `reboot`.

```sh
drivelink-cli --endpoint tcp://127.0.0.1:8765 add 5 fusion        # returns the loop id, e.g. 2
drivelink-cli --endpoint tcp://127.0.0.1:8765 set 5:2:1=250 5:2:2=true
drivelink-cli --endpoint tcp://127.0.0.1:8765 add 112 motor 2
drivelink-cli --endpoint tcp://127.0.0.1:8765 save
drivelink-cli --endpoint tcp://127.0.0.1:8765 reboot
```

Safe mode reports no running loops while `instances` still lists the offline
configuration.

## Sources

Source parameters have `is_source: true` in item JSON.

- Set one with the packed numeric reference described in
  [Sources](../../docs/protocol/core.md#sources), then `save` and `reboot`;
  `0` disconnects it. For example, `set 115:0:2=805306624` connects fusion.mock
  instance 0's IMU source to imu.i2c instance 0's yaw (type 48, signal 256).
- Read `<name>.value` and `<name>.age_us` on the consumer like any other item.

## Groups and commands

- `groups` lists slots and limits; read capacities with
  `get 0:0:18 0:0:19 0:0:20` and change them with `set`, `save` and `reboot`.
- `sub-config GROUP LOOP DIVIDER REF...` and `cmd-config GROUP LOOP REF...`
  return the new epoch and channel.
- `sub-stream GROUP [COUNT]` prints typed samples and drops stale epochs.
  `sub-csv GROUP COUNT` writes `timestamp_us`, counter and typed values.
- `cmd-send GROUP COUNTER [VALUE...]` sends one frame; no values sends a
  keepalive. Command streams have no acknowledgement, so it drains its frame
  with an ordered GET_INFO before closing. The device ignores commands while
  disarmed.
- `cmd-run GROUP PERIOD_MS COUNT [VALUE...]` arms, sends repeated frames and
  disarms when done, on SIGINT or on error.
- `keepalive GROUP PERIOD_MS COUNT` sends prefix-only frames without arming or
  taking over an existing arm session.

`cmd-run` and `keepalive` need a PERIOD_MS of less than half `watchdog_ms`. Both
stop on connection errors; supervise with `status` or diagnostics. ARM failures
include the device result and detail, and `ack-fault` never clears an active
cause. See
[Arming and safety](../../docs/protocol/core.md#arming-and-safety).

## Capture

- `capture-config LOOP DIVIDER SAMPLES PRE_TRIGGER TRIGGER REF...` takes TRIGGER
  `manual`, `testgen_start`, `value_change REF` or
  `threshold REF rising|falling VALUE`; VALUE is parsed with the trigger item's
  descriptor.
- `capture-wait [TIMEOUT_MS]` returns once the capture is done, with the
  CaptureDone event when it arrived during the call.
- `capture-read` pages every sample of a done capture. `capture-read --csv`
  prints `index,time_us,REF...` with time relative to the trigger sample,
  `(index - trigger_index) × period_us × divider`.

See [Capture](../../docs/protocol/core.md#capture-family-6).

## Test signals

See [Test generator](../../docs/protocol/core.md#test-generator-family-7)
for waveforms, target requirements, clamping and hold behavior.

- `testgen-start LOOP REF WAVE OFFSET AMPLITUDE F0 F1 DURATION_MS REPEAT` needs
  an armed device and an independently fed command watchdog; `testgen-wait` does
  not feed it. Use zero for unused frequencies.
- `testgen-wait LOOP [TIMEOUT_MS]` returns once the test is done, with the
  TestgenDone event when it arrived during the call or up to 500 ms after the end.
- `testgen-stop` is idempotent.
- `testgen-run GROUP PERIOD_MS TIMEOUT_MS LOOP REF WAVE OFFSET AMPLITUDE F0 F1 DURATION_MS REPEAT`
  arms, feeds prefix-only keepalives through an already configured GROUP, starts
  the test, waits up to TIMEOUT_MS and disarms on completion, interruption or
  failure. PERIOD_MS must be less than half `watchdog_ms`.

## OTA

`ota-upload IMAGE [--upload-only | --no-confirm] [--window 1..4]` uploads,
reboots, verifies the running image and confirms it.

- `--upload-only` stops before boot selection; `--no-confirm` leaves the
  candidate unconfirmed. The window defaults to 4.
- It waits up to 30 s for the device to come back, 90 s for an H723, whose loader
  installs the image first.
- The JSON result is OTA STATUS plus `rebooted` and `confirmed`.
- **Held back.** If the new image [lost something](../../docs/protocol/ota.md#what-holds-back-the-confirm) that the old one had,
  it stays unconfirmed: exit 6, with the reason. `ota-confirm` keeps it, and `reboot` goes back. With `--no-confirm` the
  command succeeds and lists the reasons in `held_back` (`layout_invalid`, `config_lost`, `module_failed`).
- **An older device** is brought up to date the same way. First it prints a warning, also in `older_warning`: its
  configuration can't be backed up, motors, encoders and servos need their hardware units set, and a BNO055 needs its
  I2C bus added. With one of these on the device the confirm is held back.
- When the file's image name differs from the one the device reports (for
  example an r2-xip file for an r8-xip board), it prints a warning to stderr,
  adds `image_warning` to the JSON and still uploads: an image that doesn't suit
  the board fails at boot and rolls back.

Recovery steps are in the [host overview](../README.md#ota) and
[OTA](../../docs/protocol/ota.md#safety-recovery-and-host-behavior).

## Versions and firmware

`versions` and the `firmware` commands use the [update library](../update/README.md). They find DriveLink's signed list,
download and check firmware, back up the configuration and install a main with its auxes as one set.

```sh
drivelink-cli --endpoint serial://COM3 firmware check
drivelink-cli --endpoint serial://COM3 firmware install --yes
```

| Command | Does |
|---|---|
| `versions` | Lists the versions of a channel. With `--endpoint`, also what each means for that device |
| `firmware find` | Lists the serial ports and the boards in a loader (an STM32 in DFU, with the reason if this PC can't open it), and with `--endpoint` the device with its auxes. `--port PORT` says what the board there is, for which it resets an ESP32-S3 |
| `firmware download` | Fills the cache, for the device or for each `--image NAME` |
| `firmware check` | Prints the verdict and the plan |
| `firmware install` | Runs the plan |
| `firmware recover NODE` | Rewrites an aux's lost bootloader, then installs its app |
| `firmware recover --port PORT` | Installs on a board on a cable, main or aux. See [below](#a-board-on-a-cable) |
| `firmware driver --port dfu://SERIAL` | Gives a board in DFU its USB driver on Windows |

- **On Ubuntu** the package gives the user who is logged in at the PC the boards on USB: STM32 chips in DFU and DriveLink's serial ports
  (`71-drivelink-usb.rules`). Over SSH the ports need the group `dialout`.
- **No command asks a question.** Without `--yes`, `install` and `recover` print the plan, change nothing and exit with 2 (`needs_yes`).
- **The version** is the newest that fits, from the channel of this CLI's own build: a release takes Release, any other
  build Main. `--channel` and `--version` choose another. A version's name tells its channel. A device that is newer than the
  list stays as it is, unless its version was withdrawn: to go back, name the version.
- **Without a network** the last list that was read is used, and the output says so (`offline`). Files in the cache need no download.
- **Files.** `--file` takes a package or a single image for the main, `--aux LABEL=FILE` one for an aux. They aren't from
  DriveLink's list, so installing them also needs `--trust-file`. A file for another bus or bus clock than the aux's is refused.
- **Auxes.** If an aux has no firmware in the version, or doesn't answer, it would block ARM after the main's update. Then nothing is installed
  (`needs_first`). Give its file with `--aux`, bring it back, or leave the auxes alone with `--main-only`.
- **Backup.** The configuration goes to a new file in DriveLink's [data folder](../update/README.md#folders), or to `--backup FILE`. If that fails, nothing is
  flashed. `--no-backup` skips it. `config apply FILE` restores it. A device of an older core version can't be backed up.
- **`--allow-core-mismatch`** installs firmware of a core version that this CLI can't operate. Nothing lifts the check of the MCU and the board.
- **Through an agent** no other client may hold the lease, and `--lease` is refused, as for `ota-upload`.
- **With `--json`** each progress report is an envelope `{"ok":true,"data":{"progress":...}}`, and the last envelope is the result. In it
  `step` is an index into `plan.steps`. A failure adds `code`, `next` (what to do, in words), `step` where one had begun, and in `data`
  the plan, what was `done` and the `backup`.

| Exit | Codes |
|---|---|
| 1 | `storage`, `backup`, `internal` (an error of this program) |
| 2 | `usage`, `needs_yes`, `needs_trust` |
| 3 | `network`, `server`, `connection`, `port` |
| 4 | `timeout`, `no_board` |
| 5 | `driver`, `no_version`, `refused`, `needs_first`, `armed`, `other_device`, `no_group`, `other_chip`, `secured`, `rejected` |
| 6 | The others: a list, package or image that isn't right, `held_back`, `unverified`, `flash`, `cancelled`, `protocol` |

### A board on a cable

For a board that is blank, whose firmware is broken, or that OTA can't update. First an ESP32-S3 on its serial port:

```sh
drivelink-cli firmware find --port COM3                            # resets the board and says what it is
drivelink-cli firmware recover --port COM3                         # the plan; the board isn't touched
drivelink-cli firmware recover --port COM3 --yes
drivelink-cli firmware recover --port COM7 --image s3aux_spi --yes # an aux
drivelink-cli --endpoint serial://COM3 firmware install --cable --yes
```

And an STM32 in the USB loader of its chip (DFU). Hold BOOT0 while you press and release NRST:

```sh
drivelink-cli firmware find                                            # lists it as dfu://SERIAL, with what it has
drivelink-cli firmware recover --port dfu --yes                        # the only one in DFU, with the image that it has
drivelink-cli firmware recover --port dfu://357334493035 --image stm32h723 --yes # a blank one
```

The published versions have no STM32 images yet: use `--file PACKAGE --trust-file`.

- **A board is reset only when you name its port:** by `find --port`, and by `recover --port` or `install --cable` with `--yes`. One in DFU is
  only read, so its plan is complete without `--yes`.
- **The image** is the one that is on the board. A blank ESP32-S3 gets `esp32s3`, so an aux and a board with PSRAM need `--image`. A blank
  STM32 always needs it, and the error lists the images for its chip. An image for another board of the same chip is refused unless you name it: an
  F411 goes from SPI to I2C with `--image f411_i2c`, also together with `--file`, whose image has to be that one.
- **The saved configuration stays.** `--erase-all` clears the whole flash, with the configuration and the name, or its first 16 MB if it is larger.
  Only the command that has it erases: completing an installation that was cut doesn't. DFU doesn't reach an STM32 board's configuration, so
  `--erase-all` is refused there. `recover` makes no backup.
- **`--board ID`** refuses any other board than that one: the MAC of an ESP32-S3, which is also the device ID of a main, or the DFU serial of an STM32. `find` shows both.
- **Buttons.** On a board without the reset circuit, and on the S3's own USB port, the CLI says which button to press and waits for 60 s. With `--json` the
  text is in `ask` of a progress report. After `find --port` such a board waits in its loader until you press RESET (`in_loader`).
- **The driver on Windows.** Windows has none for a new STM32 in DFU. With `--yes`, `recover` and `install --cable` give it the one that Windows brings along, once for each
  board, and Windows asks for administrator rights. If you decline, no firmware has changed (`driver`), but an H723 that `install --cable` sent to
  its loader waits there until you press NRST. `firmware driver --port dfu --yes` does only
  that step. In a terminal without a desktop, run it as an administrator. `--no-prompt` fails instead of asking.
- **After a cut,** or when a part could not be written, run `recover --port` again: it goes on with the same image and version. `find --port` shows
  it as `unfinished`. A file has to be named again.
- **`install --cable`** writes the main over its cable, an H723 over DFU, which it enters by itself, with the backup first. Without it, `install` takes the cable only when the device can't be
  updated over its link. It works only on this computer, not through an agent.

`drivelink-cli-test` is the same program for the tests. It reads the address of its list, its keys and the permission for plain HTTP from the
environment, flashes over TCP too, and is never installed (distribution/D-DU4b-1). `drivelink-cli` has no such option.

## Aux updates

`aux-update NODE IMAGE [--allow-version-mismatch]` updates the firmware of an
aux controller through its main ([aux updates](../../docs/protocol/aux-update.md)).
The device must be disarmed; it doesn't reboot.

- `NODE` is the aux's `link.aux` instance: its label or `TYPE:INSTANCE`.
- `IMAGE` is the aux app's `.bin`, built for the node's bus and clock.
- An image of another version than the main's is refused (exit 2), because it
  blocks ARM; `--allow-version-mismatch` installs it anyway.
- Ctrl-C or an error aborts the update. The aux then waits in its bootloader,
  and the same command goes on where it stopped. So does one after the CLI was
  killed, which aborts nothing.
- The JSON result is the update's STATUS plus `version`, `image` and
  `elapsed_ms`.

`aux-recover NODE BOOT_IMAGE [APP_IMAGE] [--allow-version-mismatch]` brings back
an STM32F411 aux whose bootloader is lost, through its ROM bootloader
([recovery](../../docs/protocol/aux-update.md#recovery)).

- The bus needs `boot0`, and every aux on it `nrst`. The other auxes are held in
  reset until the bootloader is written. Unplug the aux's USB data cable first.
- `BOOT_IMAGE` is the bus's bootloader (`drivelink_f411_boot_spi.bin` or
  `drivelink_f411_boot_i2c.bin`). It is written and read back; an app that is
  still intact then starts.
- With `APP_IMAGE` the app is updated right after, as `aux-update` does. When only
  that fails, the error says that the bootloader is recovered: run `aux-update`.
- After Ctrl-C or an error the aux may have no bootloader: run the command again.
  It starts over.
- The JSON result has `bootloader` and, with `APP_IMAGE`, `app`, each like
  `aux-update`'s.

`aux-update-status` shows the current or last update or recovery: `kind`, `state`, `error` with a
`problem` in words, and the byte counts. `aux-update-abort` ends one.

## Time

See the [time contract](../../docs/protocol/time.md) for accuracy limits. CLI
sessions disable background periodic pings. No firmware clock is set.

- `time-ping` takes one four-timestamp sample.
- `time-sync [DURATION_S]` defaults to 180 s (1–3600), sampling every 100 ms for
  five seconds and every 1 s after. It reports raw samples, estimator snapshots,
  held-out predictions, timeouts and dropped events.
- JSON samples add `mapping_valid`, `mapping_generation`, `mapped_host_us` and
  `mapped_uncertainty_us` from the Session fit; host fields are null when the
  mapping is invalid.
- Through an agent, both commands ping the agent: the `esp_*` fields are agent
  monotonic times, `mapping_valid` reports the composed device clock, and mapped
  host fields stay null.

For the bare-board stability check, run
`host/test/time_smoke.py --cli <cli> --endpoint serial://COM3 --duration 180`,
then repeat with `--traffic`.

## Through an agent

[`drivelink-agent`](../agent/README.md) owns device ports and shares each device
with several clients ([agent protocol](../../docs/protocol/agent.md)).

```sh
export DRIVELINK_AGENT_TOKEN=...            # or --token TOKEN
drivelink-cli --endpoint tcp://127.0.0.1:47620 agent-devices
drivelink-cli --endpoint tcp://127.0.0.1:47620 --device base info
drivelink-cli --endpoint tcp://127.0.0.1:47620 --device 02444c000001 --json get 0:0:4
```

- `--device ALIAS|ID` routes every command through the agent; ID is the device
  ID as `info` prints it, 2–32 lowercase hex digits. It needs a `tcp://`
  endpoint and a token from `--token` or `DRIVELINK_AGENT_TOKEN`; otherwise it
  is a usage error (exit 2). Without `--device` the token is ignored.
- `--client-name NAME` (default `drivelink-cli`) is shown to other clients, with
  kind `cli`.
- Agent refusals (bad token, unknown or offline device, missing lease) exit 5
  with the agent's `result` and `detail`.

| Command | Readable output | JSON |
|---|---|---|
| `agent-devices` (no `--device`) | `ALIAS online\|offline ID NAME ENDPOINT clients=N`, followed by ` holder=CLIENT_ID:NAME (KIND)` when a client holds the lease (`-` for an unknown ID or empty name; KIND is `gui`, `cli`, `ros` or `other`) | `data.devices` holds `{alias, online, device_id, name, endpoint, clients, holder_id, holder_name, holder_kind}`. `device_id` is `null` until the agent has read it. An unheld lease gives `holder_id` 0, empty `holder_name` and `null` `holder_kind` |
| `agent-clients` (needs `--device`) | `CLIENT_ID NAME (KIND)`, with ` [holder]` on the lease holder | `data.clients` holds `{client_id, name, kind, holder}` |
| `agent-browse [--timeout-ms N]` | `INSTANCE ADDRESS protocol N DriveLink VERSION HOST` per agent (`?` for unadvertised values) or `No agents found.` (exit 0) | `data.agents` holds `{instance, host, port, address, endpoint, addresses, from, proto, version}`. `address` is `a.b.c.d:port`, `endpoint` is the `tcp://` form, and `proto` is `null` when absent |

`agent-browse` takes no endpoint, device, token, lease or arguments (exit 2
otherwise). It runs one IPv4 mDNS browse for `_drivelink._tcp` for N ms (default
1500, 100..10000). Loopback agents and agents started with `--no-advertise` do
not appear.

**The lease.** `--lease` (needs `--device`) takes the control lease before the
command, preempting and disarming the current holder. Arming, command groups and
exclusive operations need the lease or an unheld, disarmed device; otherwise
they fail `Busy/LeaseRequired` (exit 5, detail 58). See
[The lease](../../docs/protocol/agent.md#the-lease).

**Process lifetime.** Each CLI process is one agent client, so its lease and
groups end with the process:

- When the process exits, the agent disarms the device and clears the process's
  command groups, so `--lease arm` disarms again at once.
- `sub-config` does not outlive its process; `sub-stream` or `cmd-send` in a
  later process finds the group unconfigured.
- `ota-upload` opens its own session and refuses `--lease`, so OTA through an
  agent works only while nobody holds the lease.

Use a long-lived client, such as the GUI or an agent-protocol script, to keep a
device armed or a group configured.

## Diagnostics and the loader

- `task-stats` prints one row per task: `name`, `free_bytes` of stack, and
  placement (`requested`, `initial`, `initial_cpu`, `effective`, `cpu`; -1
  unrestricted, -2 unavailable). Names are `main`, `link_rx`, `link_tx`, `diag`,
  `timer`, `core_cfg`, `usb_service`, `watchdog` and `core_loop_N`. See
  [System](../../docs/protocol/core.md#system-family-1).
- `heap-stats` prints the task heap's `free_bytes`, `min_free_bytes` and
  `largest_free_bytes`. Only the STM32H723 reports it; the ESP32-S3 and vdev
  report zeros.
- `crash-record` prints `reset_reason` and `kind` (0 reset, 1 panic,
  2 watchdog); a panic or watchdog adds `cpu`, `pc`, `cause`, `address`, `task`
  and `elf_sha256` of the crashed build.
- `reboot-to-loader` reboots into the ROM loader (ESP32-S3 download mode,
  STM32H723 ROM DFU). It is refused while armed; vdev answers
  `InvalidArgument/Unsupported`.
- Diagnostic records in `events` carry `error_category` and the raw platform
  `error` ([diag v4](../../docs/protocol/diag.md)).
- **Test hooks.** `bench-crash` and `bench-stall LOOP DURATION_MS` are refused by
  normal firmware and normal vdev. Bench-enabled firmware or
  `drivelink-vdev --allow-crash` accepts them.

## Updates of DriveLink itself

These take no endpoint. They need an installed copy: from the setup on Windows, from the Debian packages on Ubuntu.

| Command | `data` |
|---|---|
| `app check [--channel release\|main]` | `version`, `channel`, `can_update`, `previous` (what `app rollback` installs, or `null`), `apt_source`: `null`, or `{channel, in_the_way}`, and `available`: `null`, or `{version, published, changelog, size, older, notes}` |
| `app update [--channel release\|main] [--yes]` | `from`, `to`, `started`, `done`, `log`, and `next` when the agent still runs the version before. When there is nothing newer, `started` is false. The download prints `{"progress": ...}` envelopes before it, without `--json` lines on stderr |
| `app rollback [--yes]` | The same for the version before |
| `app source release\|main` | `apt_source`. Ubuntu: only sets the channel that apt gets DriveLink from |

- **Channel:** without `--channel` the one of the installed version; a development build looks at `main`.
- **Without `--yes`** nothing is changed: the message names both versions (exit 2, `code` `needs_yes`).
- **Windows:** `started` means that the setup runs. It replaces the files after this process has ended, so the next `app check` shows the new
  version. `log` is the setup's log. It is refused while a DriveLink window is open (`in_use`), because nothing may close one that drives a motor.
- **Ubuntu:** `done` means that the packages are installed, and `log` has what apt said. Without root it asks for an administrator's password in the
  terminal. [What it changes](../update/README.md#on-ubuntu).
- **Exit codes** besides the usual ones: 1 when apt failed, 5 when the password wasn't given (`denied`) or another file has the apt source
  (`apt_source`).

## Tests

The CLI consumes typed library results and owns JSON formatting in
`src/format.cpp`. `src/main.cpp` reads the global options and opens the session.
Each command that runs in one is a function in the `src/commands_*.cpp` of its
topic, listed in the table at the end of that file. A new command goes there and
into `--help` in `src/main.cpp`.

**`host-cli-replay`** (CTest) serves a synthetic descriptor from a fake peer.

- It compares 32 readable and JSON outputs: events, action, subscription,
  capture and CSV, plus `info`, `types`, `items`, `get`/`set`, a device refusal
  and usage errors.
- It boots the peer while a command connects: `events` prints the records of the
  boot, and other commands exit with 6.
- It asserts the argument-parsing contracts (exit codes, the JSON error
  envelope, `--help` and the option each error names) without recording their
  wording. They pass whether the CLI rejects bad arguments before or after
  connecting.
- On Linux it also interrupts an in-flight testgen START and requires DISARM
  plus the original null-status output when no STATUS was read.
- Only documented dynamic fields are normalized, and `info`'s `protocol_version`
  is recorded as a placeholder.
- Do not re-record fixtures to make a changed implementation pass.

**`host-cli-commands`** runs the commands that no other test runs and compares
the messages of most refusals of wrong arguments against vdev. A changed message
changes there too.

**`host-integration`** checks the JSON field names of the diagnostic commands
against vdev. `host-config-cli` and `host-config-plan` cover the `config`
commands. See [host/test](../test/README.md).
