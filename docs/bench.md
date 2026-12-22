# Bench board

Reference for bench setup and recovery. See the [board state](../plans/hardware-checklist.md#board-state),
[hardware checklist](../plans/hardware-checklist.md) and [run log](../plans/hardware-log.md).
Build, flash and bench-build commands are in the [development guide](development.md).

## The board

- ESP32-S3 (QFN56 rev 0.2, 8 MB PSRAM, 16 MB flash) with the dual-slot OTA
  partition table. The firmware uses the 4 MB table (two 0x1F0000 slots) on
  every image; a board still on the older 16 MB table keeps it through OTA
  until a USB flash of `bench_fw.py normal` writes the new one. The latest BNO055 run used SDA 41 and SCL 42. Check the
  [board state](../plans/hardware-checklist.md#board-state) before using the bench.

## Ports on this PC

The tools find the board's port themselves: `--port auto` (`tools/bench_fw.py`,
the default) and `--endpoint auto` or `serial://auto` (`tools/dev.py`, the
VS Code tasks' default) take the main board's protocol port from
`bench.local.toml` by its USB serial, as the HIL runner does.
`python tools/doctor.py --for bench` checks the inventory, that its ports are
connected, and the bench lock path. The COM numbers below are this desk's
example; another PC gets its own.

- **COM3** is the CH343 adapter on UART0 (GPIO43/44). It carries the protocol and
  also flashes the board through DTR/RTS.
- **COM4** is the ESP32-S3 native USB port; the firmware console is disabled,
  and the cable carries [JTAG](#jtag) and USB flashing.
- **COM5** is the CH343 adapter of the second devkit (`1cdbd446eba8`), the
  aux for the aux controller's bring-up. It runs the
  [S3 aux target](../aux_controller/targets/esp32s3/README.md): flash it and
  read its console (boot log and stats lines, 115200) through COM5. Its board
  files use GPIO 10-13 (SPI) and 4/5 (I2C), DriveLink's bench pins for its
  aux buses.
- **STM32H723 USB CDC** was last seen on COM10. Resolve this port by the
  WeAct's 24-hex UID in the inventory because Windows can assign a different
  port after DFU. The S3 and H723 can run independently.

## The board through the agent (WSL)

`drivelink-agent` is Linux only. To put the board behind it, lend COM3's
adapter to WSL with `tools/wsl_serial.py` (one-time setup: `usbipd bind` in an
admin shell and the `dialout` group in WSL; see
[development.md](development.md), "Serial adapter in WSL"). `run` attaches it
(it shows up as `/dev/ttyACM0`), runs the command and always gives it back:

```
python tools/wsl_serial.py run -- wsl.exe --exec bash -c 'drivelink-agent --port 47620 --token <token> --device "bench=serial://$DRIVELINK_WSL_TTY@921600"'
```

Windows reaches the agent at `127.0.0.1:47620` (WSL forwards localhost).
While it is attached, COM3 is gone from Windows. Stop the agent (Ctrl+C) to
give the adapter back before flashing or a direct check. The GUI's PC check
`gui_remote_tests benchRemote` (`DRIVELINK_GUI_BENCH_AGENT=127.0.0.1:47620`,
`_TOKEN`, `_DEVICE=bench`, `_CLI=<drivelink-cli.exe>`) runs against it and
writes nothing to the board. Over serial the agent keeps the port across a
REBOOT, so its Boot path runs here (a TCP vdev looks like device loss).

### The agent package in WSL (H3c)

The Ubuntu-26.04 distro runs systemd, so the packaged agent runs there as a
service. `host/test/deploy_check.py` installs the `build/deb/` packages (after
the `deb` check). It adds the board through the udev name and
`drivelink-agent --list-ports`, checks that an upgrade leaves the service's
MainPID alone, then removes and purges. It needs root, given with
`wsl -u root`; the user approved that for this check on 2026-11-20. Run it
through `wsl_serial.py run`, which attaches the CH343 for the run and always
gives it back:

```
python tools/wsl_serial.py run -- wsl.exe -d Ubuntu-26.04 -u root --cd <repo> --exec python3 host/test/deploy_check.py --debs build/deb --phase all
```

`--endpoint vdev` is the same run without the board (the installed vdev as
the device). The CH343 shows up as `/dev/drivelink/<USB serial>` and also as
`/dev/ttyACM0`. It only reads (`info`, `status`); the agent DISARMs the board
when it opens it and when it stops. The check needs a distro without
`drivelink-agent` installed and leaves none behind.

### Finding the agent (mDNS)

An agent bound to a LAN address advertises itself (`_drivelink._tcp`); one
bound to `127.0.0.1`, as above, never does. In WSL that needs mirrored
networking (`networkingMode=Mirrored` in `%USERPROFILE%\.wslconfig`, then
`wsl --shutdown`), so WSL holds the PC's LAN address; the agent then shares
UDP 5353 with Windows' own mDNS. `drivelink-cli agent-browse` inside WSL finds
it, and so do other machines on the LAN, but the GUI on the same PC cannot:
Windows' own multicast never reaches mirrored WSL, and Windows reaches the
agent's LAN address only with `hostAddressLoopback=true` and a Hyper-V
firewall rule. On one PC, bind the agent to `127.0.0.1` and type
`127.0.0.1:47620`. Mirrored mode keeps the localhost
forwarding `benchRemote` uses. `gui_remote_tests benchDiscovery`
(`DRIVELINK_GUI_BENCH_DISCOVER=<instance>`, `_TOKEN`, `_DEVICE`) is the check
for a GUI on another machine than the agent.

## Serial traps

- **First open resets the board.** The first time the adapter's port is opened
  after a flash, the board resets and the first command is lost.
  `smoke_protocol_firmware.py` retries its first query for this reason.
- **Windows serial in `libdrivelink`.** Asio's `flow_control(none)` reasserts
  DTR/RTS and resets the board, so keep the bootstrap lines that `open()` leaves
  disabled. A native Win32 `AccessDenied` or `FileNotFound` at reopen is retried
  before any request is sent.
- **Status backlog.** On Windows over the CH343, each new CLI process reads queued
  status frames, not the newest one, so a check that polls `status` sees device
  events late. Judge timing from device data (timestamps, overrun counts), as
  `motor_smoke.py --stall` does. Never time anything with host clocks over the
  CH343.
- **Native USB and reboots.** Native USB (`USB-Serial-JTAG`) control-line
  transitions can reset the ESP (reset reason 11, `ESP_RST_USB`). After any USB
  flash/JTAG reset, establish readiness with GET_INFO before cleanup mutations.
- The host PC bugchecked (0xD1) once during an F5a-2 run on the CH343; the rerun
  passed. Rerun once before suspecting the firmware.

## JTAG

Use `python tools/jtag.py` ([commands](development.md#jtag-debugging-toolsjtagpy)).

**Rules**

- **Cut motor power or DISARM first.** A halt stops control and safety code, but
  the PWM outputs keep their last value. The tool warns; it does not check.
- **Reboot before arming.** OpenOCD turns all watchdogs off at the first halt and
  they stay off until a reset.
- **Check that nobody else uses the board** (a GUI or CLI on COM3, another
  session) before attaching: a halt freezes their link too.
- **Agents.** While the board is bare, an agent may attach, halt, read and resume
  without asking. It asks before writing memory or registers, calling functions,
  or resetting through JTAG, and before any session once a motor or sensor is
  attached.

**Traps**

- **Use `tools/jtag/openocd.cfg`, not `board/esp32s3-builtin.cfg`.** The stock
  config resets the board when GDB attaches (memory protection is on) and leaves
  it halted when GDB leaves.
- **Resume on `gdb-detach`, never `gdb-end`.** `gdb-end` comes at every stop. A
  resume there ran a core behind GDB's back and, once, left the firmware stuck in
  `esp_timer`'s list with no watchdog to recover it.
- **Port 3333** can be reserved by Hyper-V (`netsh interface ipv4 show
  excludedportrange tcp`), so the tool uses 23333 and 23334.
- **The first GDB connection** to a new OpenOCD mixes up task names and registers.
  The tool makes a throwaway connection first.
- **Don't `stepi` the idle task**: a step of `waiti` fails and GDB hangs.
- **`xtensa-esp32s3-elf-gdb.exe` is a wrapper.** Killing it leaves the real GDB
  running; end the process tree.
- **Overruns are expected.** A one-shot command costs about 45 ms of halt (45
  overruns at 1 kHz), plus every stop.

## HIL pin approval

The A3 runner may drive inventory GPIOs explicitly declared unconnected after
it acquires the shared bench lock and verifies the matching board is clean and
disarmed. The inventory must declare an unloaded bench with the driver supply
and motor off. Resolve every test GPIO from that inventory. The inventory
loader refuses the GPIOs that are not module pins of the S3 devkit
([its pin table](boards/esp32s3_devkit.md): 19–20, 22–37 and 43–44). Direct pin tests
still require per-run approval. Wired harness approval starts with Phase C
qualification. During A3 validation, obtain per-run pin approval before
driving any outputs.

The same standing approval covers the WeAct MiniSTM32H723 (multi_controller/D-55), qualified by
two clean bare runs under per-run approval on 2026-12-16 (M10a): the runner may
drive the STM32 pins its entry declares in `[boards.h723.harness] unconnected`,
and the `roles` drawn from them, under the same conditions (shared lock held,
the matching H723 clean and disarmed, an unloaded bench with the driver supply
and motor off). It covers only those pins: the fixture's NRST and LED lines
keep their M9c terms, and direct tests and the M10b harness still ask per run.

On a wired Harness v1 bench, keep the bare motor and servo roles in
`harness.roles` on separately verified unconnected pins (for example,
`pwm = 6`, `dir = 7`, `imu_sda = 8`, `imu_scl = 9`), keep `14` eligible pins in
the bare motor pool, and record the fixture signal mapping in
`harness.fixture_roles` (`pwm = 39`, `dir = 40`, `servo = 16`, `enc_a = 17`,
`enc_b = 18`). The inventory rejects any overlap with the bare roles or
`harness.unconnected`. Direct reset checks and `GPIO0` (`ENTER_BOOTLOADER`)
still require per-run approval. Once Harness v1 is qualified, an unloaded,
disarmed S3 whose identity matches `inventory.boards.main` may use one
unattended open-drain `EN` reset pulse (`GP18` via `open_fixture_for_reset`,
holding `bench.lock` before `fixture.lock`) strictly after an intentional
`bench-stall`; unexpected loss of communication never authorizes a pulse.

## HIL runner and recovery

Set `bench.inventory` in the [machine config](development.md#toolchain-locations)
or `DRIVELINK_BENCH_INVENTORY` to the verified inventory outside the checkout.
Set `bench.lock` or `DRIVELINK_BENCH_LOCK` to the shared state path. Doctor
checks those same settings and the flash tools with
`python tools/doctor.py --for bench`. Existing `--inventory` overrides and
checkout-local inventories still work.

The runner, direct bench pytest and `wsl_serial.py run` share the configured
lock. Without a shared state setting they use the primary Git checkout’s
`build/hil/bench.lock`. Smoke scripts that call the shared
`preflight` on a physical board, and `bench_fw.py` flashes, refuse while
another live process owns that lock. They accept the runner's pytest children
and the command a `wsl_serial.py run` lends the adapter to. `bench_fw.py`
holds the lock while it flashes. GUI bench tests fail, rather than skip, when
the lock file or a recovery record is present. `hil.py lock` displays the
owner and `hil.py unlock` only clears a provably stale owner. A recovery
record survives stale-lock takeover.

The runner builds the main image in `firmware/targets/esp32s3/` with
`bench_fw.py` and replaces only the verified active app slot. It checks the
device identity, production partition table and OTA
select data before an app write. `bench_fw.py hil-app` builds the UART test
app for this path. Its default standalone partition layout is unsuitable
for a whole-image flash over DriveLink’s production layout.

On the S3 the runner's `normal` and `bench` images are built on r8-xip, the
image the bench board runs, and `generic` is a fourth runner image: the
normal firmware on the generic S3 image. Nightly runs the full suite on
r8-xip, then every normal-image case again on generic; `bench` and `hil-app`
are not rebuilt on generic, and the OTA case runs only from the r8-xip
baseline. Changed-path runs stay on r8-xip unless a change touches what
differs between the images (`AFFECTED_GENERIC` in `hil.py`: the image
fragments and partitions, the PSRAM and capture memory code, the pin-group
logic in `core` and the S3 hwcaps, the app descriptor and image identity in
GET_INFO, `bench_fw.py` and `s3_images.py`). Then `hil.py affected` prints
`generic: bare cases also run on generic` and `run --affected` also runs the
bare normal-image cases on generic. `--generic` asks for the same on a
`--suite bare` or `bare-bench` run. Every run restores the r8-xip normal
image. Before a `v*` tag, `python tools/hil.py release-check [REV]` on the
bench PC needs a nightly of that commit (default `HEAD`) in the run folders
beside the lock that `review` accepts, ran unfiltered from a clean checkout,
passed, and passed every normal-image case on generic that passed on r8-xip
(the OTA case aside). It exits 1 and names what is missing otherwise. This
is a manual step: no workflow runs it. r2-xip stays untested on
hardware until an R2 board joins the bench.

Select the WeAct inventory entry with `hil.py run --board h723 --suite bare`.
It uses `bench-h723.lock` and `bench-h723-recovery.json`. The default lock
lives beside the S3 lock. Set `DRIVELINK_H723_BENCH_LOCK` to the same absolute
path for manual tools and the service when overriding it. The H723 runner
verifies the CDC identity and updates the app over OTA when the board answers
with an idle engine, a confirmed app and enough capacity (multi_controller/D-146). It follows
the slot the update lands in and records it in the recovery record. A board
that refuses the preflight stops the run with nothing written. A board whose
CDC port does not answer, or whose app reports capacity 0 (an app from before
M9a, or one whose NOR does not answer), falls back to ROM DFU, which keeps the
logical slot. The runner still checks for `STM32_Programmer_CLI` before it
starts, because DFU is the fallback and recovery path. Over DFU it programs
the app sectors for the matching serial. It writes the app's first flash sector, which holds the vector table, after the
rest of the image (ROM DFU erases each sector a write touches, so a smaller head
would erase what the tail just wrote). The loader launches any app whose vector
table looks valid, so an interrupted write leaves that sector erased and the
loader holds at "no valid app" instead of running a partial image. It verifies the running ELF digest
after CDC reconnects. When a clean H723 is running factory defaults for the
first time, save its current layout and reboot so the runner can verify the
loaded baseline. The pinless H723 suite includes a three-minute clock check
at idle and another under traffic. The bare pin cases (`test_h723_pins.py`,
M10a) drive the roles in `[boards.h723.harness.roles]`, STM32 pin names that
must also be in `unconnected` (see `docs/bench.example.toml`). The inventory
refuses the WeAct's own pins (`bench.h723_pins.BOARD_PINS`). A case whose
roles are missing is deferred. The measured H723 fixture cases
(`test_h723_fixture.py`, M10b) measure `[boards.h723.harness.fixture_roles]`
on Fixture Protocol v4 (`--suite fixture` and `--suite nightly`), keeping those
six pins separate from bare `roles` and `unconnected`. The shared-timer case
also needs bare `dir_b` declared unconnected. For each approved M10b run,
pass `--confirm-pins` to `tools/hil.py run` or direct pytest. Without it,
measured cases are deferred. Recovery (`--suite recovery`) requires only
`[boards.h723.fixture]` (`reset_target = 2`, `led = 26`).
For shared fixture changes, the affected selector includes the measured S3
suite on S3 and `nightly-recovery` on H723. The latter runs the measured and
recovery cases in separate pytest sessions under the same board and fixture locks.
Wired aux cases in `aux_hil_bench.py` use `bench-aux-peer.lock` for the shared peer.

Run folders sit beside the lock, in the primary checkout’s
`build/hil/<run-id>/`, so removing a worktree does not remove them. Retain
the run folders referenced by the hardware log. The report holds every attempt
and points to pytest output, JUnit XML, stack captures, and bounded CLI
transcripts. When a `save` fails, the bench `Device` reads `diag-info` and
`diag-entries` before anything recovers the board and appends them, with the
failed command's envelope and its `diag` records, as one line of
`save-failures.jsonl` beside the transcript. The run's summary line and drafted log row count the tests that
passed only after a rerun; such a run still exits 0.
Nightly includes the nine qualified Harness v1 fixture cases (`test_fixture.py`,
covering `normal` and `bench` `bench-stall` `EN` recovery) when the inventory
declares `fixture` and qualified `harness.fixture_roles`. `python tools/hil.py
run --suite fixture` runs only those fixture cases (`normal` and `bench`). On
a `fixture`-tagged inventory, missing fixture ports, identity mismatches, missing
`harness.fixture_roles`, or failed `SELF_QUAL` are coverage failures; inventories
without `fixture` report fixture cases as deferred. The runner holds `bench.lock`
before `fixture.lock` and records both board identities in `report.json`.
The existing bare and UART cases still follow their normal nightly workflow.

The stack floor is more than 1,024 free bytes. The normal and guarded S3 builds
report stack marks through `task-stats` on the DriveLink connection. Commit both maps in the HIL stack baseline
with their run IDs in the hardware log. An empty map allows baseline
collection and still applies the absolute floor. A seeded map additionally
allows a decrease of up to 256 bytes.

A pending recovery record (`build/hil/bench-recovery.json` next to the lock)
blocks every later run, direct bench pytest, lend, `preflight` and every
`bench_fw.py` image except `normal`. The record notes whether any write or
test could have changed the board. Before restoring, the runner sends DISARM;
a latched fault does not block the normal-image flash, whose reboot clears it.

If restoration fails, keep the board unloaded and follow the printed
`hil.py recover RUN` command. It revalidates the saved board and image before
restoring normal firmware and checking the layout. If one test left its
layout recovery record, the runner uses that record to remove only the
test’s known temporary instances and restore its settings. Reconcile any
remaining edits using the printed test recovery instructions before
retrying recovery. When no write or test began and the board still runs its
preflight app, slot and saved layout, the runner and `recover` clear the
record without flashing and report that normal firmware was not restored.

The runner copies its host CLI into the run folder's `host-cli/` and records
its SHA-256, so a later host build cannot change the binary recovery uses.
`recover` refuses a missing or changed copy. The record's inventory digest
covers only the selected board: the S3 with the shared tables, or the H723
with `[bench]` and its own entry. Editing one board's entry leaves the other
board's run and recovery valid.

For the H723, use the printed recovery command for its board entry and lock.
If CDC is absent and the validated board has entered ROM DFU, recovery uses
the DFU serial derived from its saved UID. Recovery stops and keeps the record
in two other states, and its error names the state:

- **Neither port is present.** The loader is holding, with a blink code other
  than the 1 s heartbeat (2 blinks: no valid app). It has no USB.
- **CDC enumerates but does not answer.** The app is running but not
  responding.

In either state, hold K1 for 2 s until the LED blinks fast and the board
resets into ROM DFU. If that does not reach ROM DFU, hold BOOT0 while pressing
NRST. Then rerun the printed recovery command. It verifies the saved app,
layout, settings, and disarm before clearing the record. With the M9c fixture
binding (`[boards.h723.fixture]`, NRST on `GP22`), the runner reaches ROM DFU
unattended through a double NRST inside the loader's window; BOOT0 is not
wired, so without that binding these states need the steps above by hand.

If S3 recovery cannot finish, for example because a full `bench_fw.py normal`
flash moved the boot slot, restore by hand:

1. Flash normal firmware with `python tools/bench_fw.py normal` (the r8-xip
   image the runner uses; `--image generic` is the fallback). While the
   recovery record is pending, only these two images may be flashed.
2. Compare `drivelink-cli info`, `instances` and the settings with the run's
   `snapshot.json`. To restore them, copy the file and run
   `python host/test/aux_bus_bench.py --cli <cli> --endpoint serial://COM3 --restore <copy>`
   (it deletes the file it restores from).
3. Confirm the board is disarmed and that `drivelink-cli --endpoint serial://COM3 bench-crash`
   is refused (exit 5).
4. Only then delete `bench-recovery.json`, and record the manual recovery in
   the hardware log.

## Scheduled Windows bench

The private [control repository](https://github.com/drivelinkorg/drivelink-hil-ops)
owns the self-hosted workflow and service setup. Register the Windows runner
with that repository as a non-admin service and label it `drivelink-bench`.
Grant write access only to the bench maintainers and read access to artifact
readers. Keep the publisher App installed only on the public DriveLink repo.
Its private key belongs in the private Actions secret used by the hosted
publisher job.

Set `DRIVELINK_BENCH_LOCK` to the same absolute path for the service and all
manual tools on the bench PC. Set `DRIVELINK_BENCH_INVENTORY` for the service
to the verified inventory outside the source checkout. The service and manual
operators need permission to use the shared lock and recovery directory.
Verify the protocol USB identity (and aux console if used), the board ID, the required
GPIO roles and the unloaded equipment under the service account. Use the
[inventory template](bench.example.toml) for the file format.

The workflow retains the bench source checkout beside the shared run folders.
Keep it with the run evidence if a recovery record exists, since the printed
command references that checkout and its host binaries. Recover the board
before another run changes the checkout. Acquire the same lock from manual
processes. A scheduled attempt that encounters a live owner records
`Skipped: bench busy` before host validation or port access.

Dispatch `hil.yml` from the control repo default branch and put the DriveLink
branch name and reviewed full SHA into the `ref` and `sha` inputs. Keep
`HIL_NIGHTLY_ENABLED` unset until the [B1 qualification](../plans/hil_automation/phase-b1.md)
and dispatch checks pass. Once enabled, scheduled runs resolve the protected
`main` tip at 04:17 IST (`hil_automation` until it was promoted with
`aux_controller` on 2026-12-10). The private Actions run stores the
evidence. A matching public PR gets the SHA, counts, reruns and restore status.

## Smoke scripts

- `firmware/test/uart_comm/smoke_protocol_firmware.py`: diag v3 and time v1 on the
  main firmware. It creates no instance.
- `firmware/test/uart_comm/smoke_core_firmware.py`: the core with mock instances,
  which it removes again. `--safe-mode` needs a `CONFIG_CORE_BENCH_CRASH=y` build;
  flash the normal firmware again afterwards.
- `host/test/hardware_smoke.py`: the same through the CLI. It refuses to run with
  pending edits, and restores the layout and rates it found.
- The module smokes (`motor_smoke.py`, `imu_smoke.py`, `capture_smoke.py`,
  `testgen_smoke.py`, `ota_smoke.py`, `loop_affinity_smoke.py`, `time_smoke.py`)
  are described in [host/README.md](../host/README.md). Every one restores the
  layout and settings it found.

## Auxiliary controller Phase 7

The [Phase 7 checklist](../plans/hardware-checklist.md#aux-bus-bring-up-phase-5c-and-7)
uses two S3 devkits and jumpers. Use the normal DriveLink image on COM3 and the
[S3 aux image](../aux_controller/targets/esp32s3/README.md) on COM5. Record
the main and aux builds and the wiring. Obtain approval for the outputs
before any flash or stimulus.

1. Disconnect GPIO4–5 and GPIO10–15 on DriveLink and leave the driver supply
   off. Run `python host/test/aux_hil_bench.py --cli <cli> --case bare --out build/hil/bare`.
   The runner checks both Phase 5c layouts and captures the COM5 aux console if passed.
   For an already confirmed disconnected board, `--confirm-bare-board`
   allows a run without an interactive terminal.
2. Power down and verify continuity one line at a time in both directions,
   with no shorts between signals. Join GND, GPIO10 CS, GPIO11 MOSI, GPIO12
   SCLK, GPIO13 MISO, GPIO4 SDA and GPIO5 SCL between boards. Leave the
   inter-board BOOT0 and reset unconnected. The aux uses GPIO1 PWM,
   GPIO2 DIR, GPIO6/7 encoder, GPIO8 servo PWM and GPIO14 driver enable.
   Keep the outputs unloaded for Phase 7.
3. Flash the COM5 SPI image and run the cases for SPI at 10 MHz on the
   1 kHz real-time loop. For the jumper-only I2C gate use a matched
   100 kHz main/aux clock and a 50 Hz loop. The stock runner and aux
   build assume 400 kHz, so use the matching diagnostic build and
   runner settings for this gate and record both. Strap GPIO15/16 low
   for `0x28` and GPIO15 high / GPIO16
   low for `0x29`, sampled at aux boot. Keep the harness connected when
   changing images. Use the board reset button when the runner calls for
   an aux reset.

Run one case at a time from a terminal. Use a new output directory for
each case, address, and repeat. For example:

```powershell
python host/test/aux_hil_bench.py --cli <cli> --transport spi --case steady --out build/hil/spi-steady
python -m unittest discover -s host/test -p 'test_aux*bench.py'
```

| Cases | Procedure and evidence |
|---|---|
| `steady` | Both buses. Let the counters accumulate 10,000 clean exchanges after START. |
| `hello`, `reset`, `reject` | Both buses. Start with the active bus isolated for `hello` and `reject`. Retain HELLO's board ID and table hash, the explicit unit assignments, and the diagnostic tick captures and arguments. |
| `servo`, `watchdog` | Both buses. Use a digital pad probe for unloaded 50 Hz outputs. Record command pulses and the fallback after DISARM and watchdog in both servo modes. On SPI, verify PWM and enable stay off until explicit re-arm and a fresh command. |
| `link-loss`, `request-cut` | Both buses. Hold the stimulus while verifying the fault and interlock. For SPI request interruption, leave CS, SCLK and MISO connected. |
| `sda-held`, `scl-held`, `i2c-abort` | Record held-line masks, diagnostic counts and cyclic recovery. For the missing-response trial, hold the aux in reset and save its abort, clear and reopen counts. |
| `peer` | Poll the other address as absent for each strap. Retain the baseline counts and healthy node state across multiple reply windows. |
| `agent`, unloaded ROS | Use [WSL serial lending](#the-board-through-the-agent-wsl) to expose `bench`. For unloaded SPI ROS, verify joint-state publication, zero velocity command and disarm on teardown. Return COM3 to Windows. |

For `agent`, use the CLI through the agent with device `bench`. Write
`remote.json` with the unwrapped `data` from `info` as `info`,
`instances` as `instances`, and `diag-entries` with the link cut and
after recovery as `cut_diagnostics` and `ready_diagnostics`. Do the cut
while DriveLink is disarmed. The main device identity and the aux instances
must agree with the serial run.

### Auxiliary controller Phase 8c

With both devkits bare, the existing harness verified and the driver
supply off, obtain approval to flash and use the aux PWM/DIR and encoder
pins from the Phase 7 setup. Run `aux_hil_bench.py --case closed-loop`
per transport and stack size (`--stack-bytes 4096`, then `--stack-bytes 3072`)
with separate evidence directories. SPI uses 10 MHz at 1 kHz. The disarmed
I2C repeat uses a matched 100 kHz aux image and a 50 Hz loop. The packed
full-telemetry reservation exceeds the half-period ARM budget at that rate.

The smoke stays disarmed, checks gain acknowledgement, changes the aux
rate from 500 Hz to 1 kHz and basic telemetry to full, then verifies a
clean window of at least 10,000 exchanges at zero duty. Use a normal
DriveLink image. The runner reads main task stacks via `cli task-stats`
(`GetTaskStats`) and records COM5 timing while COM3 carries the test protocol.
The link loop needs more than 1 KiB free. The runner restores the saved layout.
Back up and restore the firmware images. The
[Phase 12 powered gate](../plans/hardware-checklist.md#powered-closed-loop-acceptance-phase-12)
covers the remaining motion tests.

### Auxiliary controller Phase 12 and equipment follow-up

Use the [RP2350 fixture checklist](../plans/hardware-checklist.md#three-microcontroller-digital-fixture-phase-12)
for raw capture and controlled faults after Phase 11. Capture cyclic and
packed frames and the complete I2C HELLO, safe output and watchdog timing,
the lost-zero reversal, clear clocks and STOP under each I2C fault, and
a malformed reply before a healthy peer reply. Verify the fixture's
timing and clean pass-through before fault injection.

For the [equipment-dependent follow-up](../plans/hardware-checklist.md#aux-equipment-dependent-follow-up),
use external pull-ups for the 400 kHz I2C retest. Use a current-limited
supply, a secured unloaded motor and a hardware cutoff for powered
motor or ROS checks. Supply `--motor-settings <json>` with measured
`counts_per_rev` after 4× decoding, `gear_ratio` and commissioned
`vel_kp`, `vel_ki` and `pos_kp`. The standalone motor check allows
zero position gain. For the powered ROS check, run the existing
`host/test/ros_command_check.py` on WSL against `--device bench --joint
aux_joint=hil_pid --velocity 1 --duty-cap 0.2 --report <run>/remote.json`.
Use its first-run procedure and record disarm during teardown.

For electrical cases the runner writes `wave-template.json`. Save the
instrument export in the run directory and fill out its measurements in
`wave.json`, with the export's relative name in `trace`. When evidence
is still being analyzed after cleanup, the verdict stays pending. Run
`python host/test/aux_hil_bench.py --review <run>` to validate the added
waveform without opening any serial port. Each run writes `report.json`
with the settings, verdict and evidence paths. Phase 7 records the
two-board results in the hardware log while the electrical portions
remain pending in the full-case reports.

The runner snapshots the original saved layout before editing. If it
prints a recovery command, keep the driver supply off, return COM3 to
Windows and recover the recorded device's protocol access with NVS
preserved. Run the printed `--restore` command. After the matrix, restore
COM5 to its SPI image, verify both boards are disarmed or driving only
their configured disarmed outputs, and record the actual runs in the
[hardware log](../plans/hardware-log.md).

## Link trial

`link_probe` (built with the host tests, `host/superbuild/build/windows-mingw/test/link_probe.exe`)
runs a [link trial](protocol/core.md#link-settings-and-trial) with `libdrivelink` and
prints what it found. A rate change needs no permission; **ask before a pin change**,
which drives the new TX pin. Use normal firmware, disarmed, with nothing pending.

```
link_probe serial://COM3 --baud auto state                          # read only
link_probe serial://COM3 --baud auto trial 2000000 43 44            # confirmed
link_probe serial://COM3 --baud auto watch 115200 43 44             # left to revert, 30 s
link_probe serial://COM3 --baud auto watch 921600 17 18             # a bad pin: reverts after 120 s
link_probe serial://COM3 --baud auto trial 921600 43 44             # restore
```

`trial` must end with `OUTCOME Confirmed` and the new `BAUD`; `watch` with
`OUTCOME Unconfirmed`, then `OUTCOME Reverted` (a bad pin shows only `Reverted`).
Afterwards `state` must show `RUNNING` and `NEXT` as `921600 43 44` and `TRIAL 0`, and
the CLI must connect without `--baud`. If the board does not answer at any rate,
reset it once: a trial never survives a reset.

## Bench builds

Use `python tools/bench_fw.py bench|normal|debug|ota-image [--image generic|r8-xip|r2-xip]`
(default `r8-xip`, which suits the N16R8 bench board; see
[development.md](development.md#guarded-bench-builds)), never an edited normal
sdkconfig. r2-xip needs a board with quad PSRAM: on the N16R8 it stops at boot. Always restore `normal` afterwards and check that the board refuses
bench commands.

## Pins for real modules

Actuator PWM 4 / DIR 5, encoder 6 / 7 (nothing attached; pull-ups keep the count
at 0). `motor_smoke.py`'s pool and frequency checks use 1, 2, 10–18, 21, 39–42 and 47. Each
module names its unit (MCPWM, PCNT and LEDC from 0; the smokes set them). Avoid
the strapping pins 0, 3, 45, 46, which layout validation refuses as outputs
(`PinUnsafeAtReset`; an encoder may use them), the example IMU's I2C 8/9, and
38/48 (RGB LED on some boards).

## Stack rule

Every task keeps more than 1 KB free. Check the marks after adding a task or a
large buffer. `app_main`'s locals are large, so look at `main` after adding
anything it starts. Stack sizes: main 5632, core_cfg 6144, others 4096.

Marks with 6 loops, 12 + 12 groups and 20 mock modules (runtime settings step 2,
normal build, console): main 3552, uart_rx 2996, uart_tx 3056, diag 1728,
esp_timer 3264, core_cfg 3952 (2624 after an edit and SAVE), loops 2908 to 3080.

Marks with six actuators at six PWM frequencies, or a 5th encoder or 7th actuator
failing start (runtime settings step 3, normal build, console): main 2544,
uart_rx 2756, uart_tx 3056, diag 1788, esp_timer 3088, core_cfg 4016, loops 3064.

Latest marks (H1c normal firmware, minimum across maximum-name and affinity
observations, bytes free): main 3552, uart_rx 3028, uart_tx 3056, diag 1752,
esp_timer 3264, core_cfg 2632, core_loop_0 3136, core_loop_1 3252, temporary
core_loop_2 3168, core_loop_3 3192. F10's deeper
OTA/safety hold reached core_cfg 2064 and diag 1628. There is no OTA or time
task.

## STM32H723 bare-board checks

Reference procedure for bare-board verification of the WeAct MiniSTM32H723 V1.2
target ([target README](../firmware/targets/stm32h723/README.md)):

- **Programmer & lock:** Set `DRIVELINK_STM32_PROGRAMMER_CLI` (or pass
  `--programmer`) if `stm32.programmer` in the machine config and normal
  detection do not find it. `tools/bench_fw.py h723` holds a separate
  `bench-h723.lock` so ESP32-S3 HIL runs are not blocked (multi_controller/D-53).
- **Target selection:** With a configured H723 inventory, plain
  `bench_fw.py h723` selects its matching ROM DFU serial or checks the
  running board's CDC UID before requesting DFU. An explicit `--port`
  selects the manual ROM DFU route. `--dry-run` checks the programmer
  location and prints the route without opening the port.
- **Option bytes (multi_controller/D-77):** Read-only check via
  `python tools/bench_fw.py h723 --read-option-bytes`. Never write option bytes
  without explicit user approval. Expected defaults: `RDP=0xAA` (Level 0),
  `TCM_AXI_SHARED=0x0` (64 KB ITCM / 320 KB AXI), `CPU_FREQ_BOOST=0x0`,
  `IWDG1_SW=0x1`, `BOOT_CM7_ADD0=0x8000000`, `BOOT_CM7_ADD1=0x1FF00000`.
- **Entering ROM DFU:** Hold `BOOT0` while pressing `NRST`, or hold user key K1
  (`PC13`) for `>= 2 s` (`DfuArming` 10 Hz blink on `PE3` -> software request +
  `NVIC_SystemReset()` -> loader jumps to `0x1FF09800` before starting `IWDG1`).
  Release `BOOT0` before `--start` so the loader's non-reset normalization reboot
  enters flash instead of re-entering ROM DFU.
- **App descriptor format 2:** When upgrading from format 1, enter ROM DFU and
  run `python tools/bench_fw.py h723 --erase` once to flash both the loader and
  app. A format-1 loader cannot read a format-2 descriptor. An app-only flash
  leaves it at `CorruptImage` if the boot-state journal records an install.
  Recover by repeating the full ROM DFU flash of the loader and app.
- **Loader and app pairing:** An app needs a loader of its boot ABI or a newer
  one ([Loader and app pairing](../firmware/targets/stm32h723/README.md#loader-and-app-pairing)).
  `--app-only` over DFU first reads the loader descriptor at `0x08000400`.
  It refuses a loader without one or with a lower ABI, and it leaves the board in
  ROM DFU so that `python tools/bench_fw.py h723 --erase` can follow at once.
  If an app reaches an older loader anyway (over OTA, or written by another
  tool), it holds on 15 blinks (`LoaderTooOld`) instead of resetting. After an
  OTA install, NRST rolls back to the previous app. Otherwise hold K1 for 2 s
  to enter ROM DFU and flash the loader and app with `--erase`. Every loader
  from before boot ABI 1 needs that full flash once.
- **Flash & reset modes:**
  - `python tools/bench_fw.py h723 --loader-only --erase-all --start` (wipes chip
    so Sector 1 is blank; expects 2-blink `LoaderNoValidApp` on `PE3`).
  - `python tools/bench_fw.py h723 --erase --start` (erases chip, flashes loader
    + app, starts via `-s 0x08000000`; loader normalizes ROM state via
    `NVIC_SystemReset()`; expects 1 Hz `HealthyHeartbeat` and clean `GPIOA->MODER`).
  - `python tools/bench_fw.py h723 --app-only --erase --no-start` followed by
    physical `NRST` (erases only sectors 1–7, leaving sector-0 loader intact;
    expects 1 Hz `HealthyHeartbeat`).
- **Power-cycle, fault & DFU persistence:**
  - USB unplug/replug confirms `HealthyHeartbeat` with no false crash code after
    POR (`SRAM4` ECC guard).
  - With an M6 app, short K1 press (`50..1500 ms`) executes `UDF #0` -> 7-blink
    `CrashUsageFault` shown for that boot and cleared on next `NRST`.
  - Long K1 hold (`>= 2 s`) enters ROM DFU and stays enumerated past the ~4 s
    `IWDG1` timeout (confirm `--read-option-bytes` succeeds after >= 5 s).
  - Leave the board running `HealthyHeartbeat` and log runs in
    [plans/hardware-log.md](../plans/hardware-log.md) and
    [plans/hardware-checklist.md](../plans/hardware-checklist.md).

## STM32F411 aux Black Pill

The WeAct Black Pill (STM32F411CEU6, 25 MHz crystal) runs the aux
controller over SPI2 since aux_controller Phase 9c, or over I2C2 since 9d,
one link per image
([target README](../aux_controller/targets/stm32f411/README.md#the-images)). On its
own it is bare: USB only, no driver supply or motor. As the H723's aux it is
wired to the M11 harness ([below](#m11-h723-main-with-the-f411-aux)).

- **Inventory:** a `[boards.<name>]` entry with `kind = "f411"` and
  `flash = "dfu"`, its UID as `device_id`, and optionally `dfu_serial`
  (12 hex characters). Selected as a board, its equipment tags are
  `["bare"]` only. As the aux, `[boards.aux]` names it with `board`.
- **Entering ROM DFU:** hold `BOOT0`, press and release `NRST`, then release
  `BOOT0`. The board has no software DFU request. AN2606 lists 25 MHz among
  the crystals its USB DFU accepts, but notes that the bootloader measures the
  crystal against the HSI, so detection can be unreliable at some frequencies.
  If the DFU device does not enumerate, note it in the hardware log.
- **Flash:** `python tools/bench_fw.py f411` builds, then writes the
  bootloader of the image's bus (`drivelink_f411_boot_spi.bin` or
  `drivelink_f411_boot_i2c.bin`) at `0x08000000`, the app
  `drivelink_f411_app.bin` at `0x0800C000` and the installed-image record it
  makes from the app at `0x08008000` (since aux_controller 10a, aux_controller/D-25), each
  verified, then starts the bootloader, which checks the app and starts it.
  `--no-record` writes an erased record instead, so the bootloader holds
  (hold reason NoRecord); `--app-only` writes the app alone, leaving the
  bootloader and record on the board (the bootloader then holds BadImage
  unless the record still matches). It selects
  the DFU device by serial (`--serial`, else the inventory entry's
  `dfu_serial` or the serial its UID gives) and refuses one that belongs to an
  H723 entry. Before writing it connects and reads the chip's device ID, and
  refuses anything but `0x431` (STM32F411), with or without an inventory.
  `--dry-run` prints the route. `--image i2c` (400 kHz) or `--image
  i2c_100khz` builds and flashes an I2C image from its own folder
  (`build/i2c/`, `build/i2c-100khz/`); `spi` is the default. The script
  refuses a folder whose stamp names another link.
- **Flashing on the harness:** while the F411 is wired to the H723, flash
  it only with the H723 on a layout without `link.aux`, so SPI2 (PB12–PB15),
  I2C1 (PB8/PB9) and PD10 are idle. In ROM DFU the bootloader also listens
  as a target on SPI2 (PB12–PB15) and on I2C2 (PB10/PB3, address 0x39), as
  well as on USART1, USART2, I2C1, I2C3, SPI1 and SPI3 (AN2606 Rev 71,
  Table 84), so traffic on the harness could reach it. PD10 idle leaves NRST
  to the board's pull-up.
- **Console:** after the start the board enumerates as a CDC port,
  `0x1209:0x000F` (Device Manager shows a new COM port). Opening it prints the
  identity line (version, build ID, UID and `dfu_serial`) and the boot line
  (board, transport, node id, straps, on an I2C image the clock `i2c_hz`,
  session id, link state, then the bootloader's handoff: the reset flags it
  read, `window`, `requested`, `installed`, `sha_us` and its version), then a
  heartbeat a second and the aux stats lines every 5 s
  ([target README](../aux_controller/targets/stm32f411/README.md#console));
  the PC13 LED blinks once a second. With no main clocking SPI2 the `aux link:`
  line shows no good cycles. An F411 reset drops the port; it comes back
  under the same serial.
- **Bench mode:** `python tools/bench_fw.py f411 --startup-test hang` flashes
  the IWDG test image from `build/startup-hang/`. It stops feeding the
  watchdog after its third heartbeat (about 3 s after boot), so the board
  resets at least a second later and the CDC port drops and comes back, over
  and over. It starts no aux link. Restore the normal image
  (`bench_fw.py f411`, from ROM DFU) afterwards.

## RP2350 HIL fixture and harness v1

The dedicated HIL fixture is a Raspberry Pi Pico 2 (`RP2350A`,
[fixture/README.md](../fixture/README.md)), speaking
[Fixture Protocol v4](../fixture/docs/protocol.md) over USB CDC
(`1209:0011`, unique 16-hex serial). It is never used as an SWD `debugprobe`
(multi_controller/D-39).

- **Flashing & lock:** `python tools/bench_fw.py fixture` builds and flashes
  `fixture/build/drivelink_fixture.uf2` via `picotool` over PICOBOOT USB
  (`2E8A:000F`, bound automatically to `WINUSB` on Windows). It holds its own
  `build/hil/fixture.lock` (`DRIVELINK_FIXTURE_LOCK`), independent of the main
  S3 `bench.lock` and H723 `bench-h723.lock` (multi_controller/D-53). Pass `--via-port COMx` to
  reboot a running v4 fixture into BOOTSEL via `REBOOT_TO_BOOTSEL`. Supply
  its 16-hex `--serial`; the command verifies that the CDC board matches it.
  To migrate an older v3 or v2 fixture, enter BOOTSEL on the Pico and flash with `--serial`.
- **Open-drain reset & boot invariant:** `GP18`/`GP19` (S3 main `EN`/`GPIO0`)
  and `GP20`/`GP21` (aux `EN`/`GPIO0`) initialize Hi-Z with pulls disabled and
  only toggle low (`0`) ↔ Hi-Z; they never drive 3.3 V. Always ask before
  toggling `EN`/`GPIO0` on a board. For fixture-driven reset, acquire the
  target's `bench.lock` before `fixture.lock` and use the inventory reset
  binding. The shipped bindings are the S3 main, the S3 aux and, since M9c,
  the WeAct H723 NRST on `GP22` (target 2) with its LED read on `GP26`.
- **Harness v1 pinout:** every signal and reset line carries a `330 Ω` series
  resistor and a common GND. The resistors limit current if a GPIO is
  accidentally configured as an output and drives against the other board.
  In Phase C1 only the self-qualification loop
  (`GP0 → GP2`, `GP1 → GP3`) and S3 main `EN`/`GPIO0` (`GP18`/`GP19`) are wired;
  S3 signal lines (`39/40/16/17/18/8/9/47/21`) stay bare until Phase C2/D.

| Role | DriveLink S3 GPIO | Pico 2 GPIO | Wired in |
|---|---|---|---|
| Self-qual (`loop_tx0/1` → `loop_rx0/1`) | — | `GP0/1 → GP2/3` (`330 Ω`) | C1 |
| `en`, `boot` (main S3) | `EN`, `GPIO0` | `GP18`, `GP19` (open-drain, `330 Ω`) | C1 |
| `en`, `boot` (aux S3) | Aux `EN`, `GPIO0` | `GP20`, `GP21` (open-drain, `330 Ω`) | E (opt. C2) |
| `pwm`, `dir`, `servo` | `39`, `40`, `16` *(was 41)* | `GP6`, `GP7`, `GP8` (capture 0–2) | C2 |
| `enc_a`, `enc_b` | `17`, `18` | `GP9`, `GP10` (quadrature out) | C2 |
| `imu_sda`, `imu_scl` | `8`, `9` | `GP12`, `GP13` (I2C target) | D2 |
| `uart_tx`, `uart_rx` | `47`, `21` | `GP17`, `GP16` (`UART0`) | D3 |
| `h723_nrst`, `h723_led` | WeAct NRST, PE3 | `GP22` (open-drain), `GP26` (read, `330 Ω`) | M9c |
| H723 `pwm`, `dir`, `servo`, `pwm_b` | `PD14`, `PC2`, `PA3`, `PD15` | `GP4`, `GP5`, `GP11`, `GP27` (`pio2` capture 4–7, `330 Ω`) | M10b |
| H723 `enc_a`, `enc_b` | `PE9`, `PA9` | `GP14`, `GP15` (`pio1` quad out, `target_id=2`, `330 Ω`) | M10b |


### M7a CDC and startup recovery

Use the unloaded H723 bench and its existing approval and lock procedure.
Flash both M7a images first. Confirm the normal firmware starts, and verify
the Windows COM port's VID/PID, board product string and full 24-digit
UID. Run `python firmware/test/uart_comm/smoke_h723_cdc.py --port COMn --uid
<expected-uid>` under the H723 lock. Record all 100 pings and the RTT baseline.
Repeat after a host-side bus reset. On the scope or OS capture, verify that
a partial request and any pending reply at reset do not carry across it.
DTR remains clear during the smoke test.

Each injection lives in a separate CMake build directory. From ROM DFU,
use `python tools/bench_fw.py h723 --app-only --erase --startup-test fault`
and then repeat with `--startup-test hang`. Fault expects seven blinks
(UsageFault). Hang expects eight (watchdog). Both must stop retrying after
three attempts and hold. Confirm NRST starts another set of attempts and
long K1 enters DFU from the hold. Use BOOT0 plus NRST to recover if needed.
Finish by flashing `--app-only --erase` with the normal build, checking cold
boot, then startup on USB power without a host and the CDC smoke after
reconnecting. Record stack marks from the debug build's `runtime_stats`
using SWD if available, or defer the measurement to M7c's structured reads.
Record actual results in the hardware log.

### M7b NOR, timers and watchdog

Keep the H723 unloaded with the drive supply off. Install the matching
M7b loader from ROM DFU with
`python tools/bench_fw.py h723 --loader-only --erase --no-start`.
Leaving the board in DFU lets the self-test observe the initial format
on a board with blank NOR. Use ROM DFU and the bench lock procedure
above for subsequent flashes.

1. Flash `python tools/bench_fw.py h723 --app-only --erase --startup-test selftest`.
   The onboard LED shows a heartbeat during the run. Expect 11 blinks for
   pass, 12 for storage failure, or 13 for timing failure. The storage test
   probes JEDEC and QE, erases and programs the first scratch sector and
   verifies the same pattern through single and quad reads. The timing
   test requires 10,000 1 kHz loop calls, 1,000 100 Hz timer callbacks and
   (since M7c) 10,000 callbacks of a 500 µs timer, with no missed periods
   and lateness below one period on each path. Before the timing run, M7c
   arms every TIM5 slot that Core left free for one deadline (each must
   fire once, and one more must be refused: stage 11, error digits armed
   × 100 + fired) and has two callbacks at one deadline cancel each other
   (exactly one runs: stage 12, error digits 10 + calls). TIM5 rollover is
   covered by the native `test_stm32_timer_service`, since a wrap takes 71
   minutes. On storage failure, the 12-blink group is followed by the stage
   (1 for init, 2–6 for scratch, 7–10 for KV, 11–12 for the timer service)
   and decimal error digits.
   Init codes 100 and above identify a NOR probe error.
2. After an 11- or 13-blink result, the next group is one blink for a
   mounted filesystem or two for a format. One group per decimal digit
   then gives the persisted boot counter. Ten blinks represent zero.
   Groups are separated by about a second of darkness, with a longer
   pause between reports. Record the counter on first boot, after NRST
   and after cycling USB power. Require an increment of one on each
   boot and a format report only when first mounting genuinely blank
   media. A short K1 press toggles two additional readings in microseconds.
   The 14-blink marker introduces loop lateness, the 15-blink marker
   timer callback lateness and the 18-blink marker the 500 µs timer's
   lateness. The 16-blink marker introduces the
   three JEDEC bytes, each preceded by a 17-blink marker and shown in
   decimal. Record all three bytes. A long press still enters DFU.
   If a prior crash is retained for the current boot, record its crash code
   before clearing it with NRST and restarting the test.
3. From ROM DFU, flash
   `python tools/bench_fw.py h723 --app-only --erase --startup-test starve`.
   This image withholds one Link RX participant's heartbeat. Expect one
   IWDG reset and a repeated eight-blink code. That code requires a valid
   current-boot Watchdog record naming `link_rx` and consumed reset
   intent. Observe two watchdog windows after the reboot and confirm
   there is no second reset. A 12-blink code indicates failed attribution.
4. Flash the separate **late-start** and **tim5-stall** images using the same
   app-only procedure. Late-start delays setup by six seconds after its KV
   checkpoint. Expect the loader to hold after the third watchdog reset.
   TIM5-stall pauses the clock once while SysTick continues. Expect the
   eight-blink watchdog attribution to tim5_clock and no second reset over
   two watchdog windows. A 12-blink code indicates failed attribution.
5. Restore the normal app, which clears the injection marker. Leave
   the board running on USB power without a host for at least two IWDG
   windows. Reconnect to Windows and run the CDC ping and reconnect smoke.
   Log actual results and record the restored board state in the hardware
   checklist.

### M7c Core, USB-loss DISARM and qualification

The H723 now runs the real Core with pinless types only (the four mocks and
`controller.cascade_pid`), so nothing here drives a pin. Keep the board
unloaded. Every step holds `bench-h723.lock`. Record the original layout,
params and build mode first, and restore them at the end.

1. Flash through the running app:
   `python tools/bench_fw.py h723 --via-port COMn` sends REBOOT_TO_LOADER,
   waits for the ROM DFU device whose serial matches the CDC UID, and
   programs that device only. It requires a nonempty port, verifies the MCU
   and WeAct board identity before reboot and requires exactly one matching
   DFU serial. Then run `drivelink-cli --endpoint COMn info` and check the
   board, MCU, build id and capability hash.
2. Run `drivelink-cli task-stats` and `heap-stats`. The fixed rows use the
   platform-neutral names `main`, `link_rx`, `link_tx`, `diag`, `timer`,
   `core_cfg`, `usb_service` and `watchdog` (mapped from `h723_main`,
   `timer_service`, `usb_cdc`, etc.), then one `core_loop_N` row per running
   loop. Every task keeps more than 1 KiB free. Record the heap's free,
   minimum and largest block, and check them again after a USB restart and
   after SAVE and REVERT.
3. Mock layouts: add a mock pipeline, set params, then SAVE, reboot, REVERT
   and FACTORY_RESET, checking each across a reboot. Then run pinless
   conformance:
   `python host/test/hil/h723_conformance.py --port COMn --out <file>`.
4. USB-loss DISARM (multi_controller/D-114): stage a mock actuator with `watchdog_ms` set to
   `1000` and a command group, close any process holding `COMn` open (so
   Windows PnP does not veto `pnputil /disable-device` with a pending
   reboot), then run `arm` and `pnputil` disable/enable back-to-back (asking
   first, multi_controller/D-73) so the detach completes inside the command watchdog window.
   After re-enumeration, STATUS shows disarmed, `last_disarm_reason` Watchdog,
   one `core.UsbLinkLost` record (code 264) and zero `WatchdogTimeout`
   (code 261), with no reset. A watchdog expiry would show `WatchdogTimeout`
   or a reset instead. If Windows sends neither a suspend nor a bus reset,
   stop and ask.
5. Time: run `host/test/time_smoke.py` idle and under traffic, and keep the
   raw reports. If it misses its criteria, stop and ask (multi_controller/D-77). Then run
   the CDC smoke (100 pings) and its `--reconnect` variant. Status
   heartbeats and diag events between replies are expected and counted;
   any other unrequested frame fails the run.
6. Crash identity: flash `--startup-test crash` and trigger BenchCrash.
   On the next boot `drivelink-cli --json crash-record` gives the fault PC
   and the crashed image's ELF SHA. `python tools/jtag.py decode <file>`
   finds the matching ELF under `firmware/targets/stm32h723/build*` and
   prints the source line. It refuses a record whose ELF is not there.
7. Repeat the M7b self-test (`--startup-test selftest`), now with the M7c
   timer-service stages, and the starve image. With Core's loops
   registered as participants, starve must still name `link_rx`. Separately,
   qualify loop attribution on an unloaded, disarmed board with a priority-1
   pinless loop and the `crash` image. Use `bench-stall` on that loop for longer
   than its supervision deadline. Verify one IWDG reset naming that loop in
   `crash-record`, followed by stable uptime. Restore the original layout.
8. Restore the normal image, the original layout and params, and the
   disarmed state. Confirm `info` reports the normal build. Log the runs and
   the board state.

### M9a loader and OTA

The board stays unloaded and pinless, with the drive supply off, and every
step holds `bench-h723.lock`. Record the layout, params and build first and
restore them at the end. Image A is the normal app in
`firmware/targets/stm32h723/build/`, image B the `crash` startup-test app in
`firmware/targets/stm32h723/build/startup-crash/`. Their ELF hashes differ,
so either can be the OTA candidate. The loader LED shows `400 ms` on and
`100 ms` off while it installs an update and `100 ms` on and `400 ms` off
while it rolls back.

1. From ROM DFU, `python tools/bench_fw.py h723 --erase --start` (M9a
   loader and image A), then
   `python tools/bench_fw.py h723 --app-only --erase --startup-test crash --start`
   (image B). `info` shows B's build id and `ota-status` shows `Idle`,
   capacity `917504` and no pending confirmation: the loader adopted the
   DFU-flashed app without a rollback.
2. `drivelink-cli --endpoint COMn ota-upload firmware/targets/stm32h723/build/drivelink_h723_app.bin`.
   The install pattern shows, then A runs. The CLI confirms it.
   `ota-status` shows A's ELF hash, the other running slot and
   `pending_confirm 0`. Reset with NRST: A still runs.
3. `ota-upload firmware/targets/stm32h723/build/startup-crash/drivelink_h723_app.bin --no-confirm`.
   B runs pending confirmation and ARM is refused (OtaPendingConfirm).
   Reset with NRST: the rollback pattern shows, A runs again on its
   earlier slot, confirmed. The host sees a rollback.
4. Start an upload of B and press Ctrl+C partway: the CLI aborts and
   `ota-status` shows Idle. Then upload B with `--upload-only`: STATUS
   shows Ready and `arm` is refused (OtaActive) until `ota-abort`; disarm
   again after checking ARM works. A full upload of B with auto confirm
   then succeeds and B survives NRST.
5. Power cuts (unplug USB), one per run, each followed by reconnecting
   and `ota-status`:
   - shortly after the install pattern starts (the backup copy);
   - late in the install pattern (internal programming);
   - during the rollback pattern after a `--no-confirm` upload and NRST.
   Each next boot resumes the same pattern and ends on a verified image:
   the new image pending confirmation after an install, the old one
   confirmed after a rollback. Record which image runs each time.
6. DFU recovery: with the running app confirmed (a pending one would roll
   back instead), `drivelink-cli --endpoint COMn reboot-to-loader`, then
   erase only the app sectors:
   `STM32_Programmer_CLI -c port=USB1 sn=<DFU serial> -e [1 7]`.
   (`bench_fw.py h723 --app-only --erase --no-start` writes the app again,
   which the loader adopts.) NRST: the loader holds at 2 blinks. Hold K1
   for two seconds to enter ROM DFU and flash A with
   `--app-only --erase --start`.
7. M7 leftovers: the loader's 3-fault and 3-hang holds (`crash` and
   `late-start`), standalone BOOT0 recovery, the `late-start` and
   `tim5-stall` images, a reset during the NOR scratch erase, the NCS,
   WP# and HOLD# checks and a littlefs compaction run.
8. Restore image A, the original layout, params and the disarmed state.
   Log the runs and the board state.

### M9b package and bench tools over OTA

Same setup as M9a: unloaded, pinless, drive supply off, `bench-h723.lock`
held by each tool, and the layout, params and build recorded first.

1. On Windows, `python tools/validate.py --only fw-h723-package`. The
   package appears in `build/firmware-h723/drivelink-h723-firmware-<ver>/`
   with the loader, the app, `memory_map.json`, `flash_args.json`,
   `README.txt` and `SHA256SUMS`. It is a development package: it uses the
   shared test VID/PID and is not a release artifact.
2. `python tools/bench_fw.py h723 --app-only --via-port COMn`
   with a build whose ELF differs from the running one. It prints
   `PASS h723: updated over OTA, running confirmed in slot N`, no DFU device
   appears and `ota-status` shows the other logical slot, confirmed. Note how
   long the install takes against the CLI's 30 s reconnect window.
3. `python tools/bench_fw.py h723 --app-only --via-port COMn --dfu` flashes
   over `REBOOT_TO_LOADER` and ROM DFU. `ota-status` keeps the slot from
   step 2 and shows no pending confirmation.
4. With the board on a normal build from another commit, run
   `python tools/hil.py run --board h723 --suite bare`. The report's image
   entry for `normal` shows `via: ota` and its slot, the cases pass and
   the runner restores and verifies the normal image, the saved layout and
   settings, and disarm. The recovery record is cleared and the report's
   `restore.slot` names the slot the board ended on.
5. Recovery notes: after an upload with `--no-confirm`, the runner and
   `hil.py recover` refuse while the board waits for confirmation. Reset it
   with NRST so the loader rolls back, then recover. An upload that fails
   partway keeps the recovery record's slot; recover restores over OTA in
   whichever slot the board reports confirmed.
6. Restore image A, the original layout, params and the disarmed state.
   Log the runs and the board state.

Expected deferrals: the second flash variant (needs a board with the other
part), the blank-NOR first format (wipes the saved layout; ask first) and a
boot with the hardware IWDG (needs an option-byte change; ask first).

### M9c fixture-driven recovery

The RP2350 fixture resets the WeAct and reads its LED, so the install,
rollback and hold checks of M9a run as HIL cases
([plan](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/multi_controller/phase-m9c.md)). The board stays unloaded
and pinless with the drive supply off.

Wiring, once, with both boards unplugged. K1 and BOOT0 stay manual: both are
active-high and the fixture never drives 3.3 V onto a target pin.

| From | To | Notes |
|---|---|---|
| Pico `GP22` | WeAct NRST | Open-drain: the fixture pulls low or releases. `RESET_TARGET` target 2. |
| WeAct NRST | WeAct 3V3 through 4.7–10 kΩ | Holds NRST high while the Pico reboots, when its pads come up pulled down. |
| WeAct PE3 | Pico `GP26` through 330 Ω | The loader and app LED, active-high, read only. |
| WeAct GND | Pico GND | Common reference. |

Then reflash the fixture (`python tools/bench_fw.py fixture --serial <serial>`
from BOOTSEL: the host refuses a v2 fixture) and add the binding to the
WeAct's entry in `bench.local.toml`:

```toml
[boards.h723.equipment]
tags = ["bare", "fixture"]

[boards.h723.fixture]
reset_target = 2
led = 26
```

The shared `[fixture]` table names the Pico as for the S3. Without the
binding the recovery cases report deferred.

`python tools/hil.py run --board h723 --suite recovery` builds image B (the
`variant` startup mode: the normal app with `+b` in its version, so its ELF
differs), the `fault` and `hang` images, and runs, in order:

- `h723_fixture_qual`: an NRST pulse resets the uptime and a 5 s trace
  decodes as the heartbeat. Run it alone first with `--only qual`.
- `install_reset[early, middle, late]`: a calibration install of B times the
  install pattern, then an NRST at 15, 50 and 85 % of it. The next boot shows
  the install pattern again, the app reports `OtaLoaderResumed`, and B runs
  pending confirmation.
- `unconfirmed_rollback` and `rollback_reset[early, late]`: B uploaded with
  `--no-confirm`, one NRST starts the rollback, and a second NRST at 20 or
  65 % of it. A runs confirmed in its earlier slot.
- `erased_app_hold`: the app sectors erased over ROM DFU, NRST, the LED
  shows 2 blinks and no CDC port appears. Two NRSTs 0.8 s apart, the second
  after the 0.5 s window, leave the loader holding with no ROM DFU device. A
  double NRST (two pulses 0.2 s apart) brings the loader into ROM DFU
  (multi_controller/D-150) and DFU restores A.
- `startup_hold[fault, hang]`: the `fault` or `hang` image over DFU; after
  the third failed start the LED shows 7 blinks (usage fault) or 8
  (watchdog). One NRST shows the window and holds again; for `hang` the
  hold returns at least 8 s after the window, which proves the three
  watchdog-length starts ran (a `fault` start is too short to see on the
  LED). The double NRST reaches ROM DFU and DFU restores A.
- `install_time_capacity`: B padded to about 4 KB under the 896 KiB app
  capacity. The install time from the LED and the confirm are recorded
  against the CLI's 30 s reconnect window; a longer time is recorded, not
  failed.

The bare H723 cases run after them in the same run. Each case saves its LED
traces (`led-NN-*.json`) with its evidence and ends with A running confirmed.
After each case the harness brings A back from whatever a failed check left
(a hold, ROM DFU, B pending or A in the other slot), so one failure does not
fail the cases after it. If a run stops with the loader holding (a blink code
and no CDC port),
`python tools/hil.py recover <run>` sends the double NRST itself when the
inventory has the binding and the LED shows a loader blink code within 45 s,
then restores A over ROM DFU. A board still installing or rolling back shows
no blink code and gets no pulse.

Checks that stay by hand: a real USB power cut during an install (the
brown-out case), standalone BOOT0 recovery, the K1 hold into ROM DFU, and the
M7 leftovers in the hardware checklist.

### M11 H723 main with the S3 aux

The WeAct H723 runs `bus.spi`, `bus.i2c` and `link.aux` with the S3 aux
devkit on COM5 ([plan](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/multi_controller/phase-m11.md), Session B).
The board stays unloaded with the motor and driver supply off; hold the shared
lock. This is a wired harness (multi_controller/D-74): ask before every run that drives pins
and before every flash, and never write option bytes.

Build the H723 app, the CLI and three aux images, each in its own directory,
from `aux_controller/targets/esp32s3`:

```powershell
python tools/validate.py --only fw-h723
idf.py -B build/spi -D SDKCONFIG=build/spi/sdkconfig -D SDKCONFIG_DEFAULTS=sdkconfig.defaults build
idf.py -B build/i2c -D SDKCONFIG=build/i2c/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.board_i2c" build
idf.py -B build/i2c_100khz -D SDKCONFIG=build/i2c_100khz/sdkconfig -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.board_i2c;sdkconfig.i2c_100khz" build
```

The bare case runs before any wiring, with PB8, PB9, PB12–PB15 and PD10
checked unconnected. It checks both bus layouts, then adds `imu.i2c` (model `bno055`) as
a client of `bus.i2c` on I2C1 (PB9 SDA and PB8 SCL). The bus starts and the
IMU reports `InitFailed` with no sensor fitted. ARM is refused.

```powershell
python host/test/aux_hil_bench.py --cli <cli> --main h723 --case bare --out build/hil/m11-bare
```

Then, with power off, wire the harness and check each line for continuity,
with no shorts between signals. Fit the two 2 kΩ pull-ups and strap aux GPIO15
and GPIO16 low (address 0x28).

| WeAct H723 | S3 aux devkit | Signal |
|---|---|---|
| PB12 | GPIO10 | SPI CS0 (GPIO) |
| PB15 | GPIO11 | SPI MOSI |
| PB13 | GPIO12 | SPI SCLK |
| PB14 | GPIO13 | SPI MISO |
| PB9 | GPIO4 | I2C SDA, 2 kΩ to 3V3 |
| PB8 | GPIO5 | I2C SCL, 2 kΩ to 3V3 |
| PD10 | EN | Aux reset, open-drain |
| GND | GND | Reference |

Move those pins out of `unconnected` and into the H723's `aux_roles` in
`bench.local.toml` (the commented block in [bench.example.toml](bench.example.toml)),
with the `[boards.aux]` table naming COM5. The scripts take the H723's port,
device id, aux console, bus units and reset line from there; `--endpoint`,
`--device-id` and `--aux-console` are refused with `--main h723`.

```powershell
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport spi --case steady --out build/hil/m11-spi-steady
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport i2c --case steady --out build/hil/m11-i2c-steady
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport i2c --i2c-hz 100000 --case steady --out build/hil/m11-i2c100-steady
```

SPI runs at 10 MHz on the 1 kHz loop; I2C at 400 kHz on the 100 Hz loop, or
at 100 kHz on the 50 Hz loop with the `i2c_100khz` aux image. The H723 runs
`steady`, `hello`, `reset`, `reject`, `link-loss`, `request-cut`, `watchdog`,
`sda-held`, `sda-release`, `scl-held`, `i2c-abort`, `closed-loop` and `motor`. `link.aux` drives
PD10 open-drain and only holds it released, so when a case asks for an aux
reset, press the aux EN button. For `i2c-abort`, hold the button across a
few transfers. Ask before each run that drives pins.

`closed-loop` and `motor` also run with the H723 main (aux_controller
Phase 9b, aux_controller/D-10), as on the S3 main: `closed-loop` follows the
[Phase 8c disarmed procedure](../plans/hardware-checklist.md#closed-loop-disarmed-follow-up-phase-8c)
on SPI (10 MHz / 1 kHz) and on I2C at `--i2c-hz 100000` with the
`i2c_100khz` aux image, at `--stack-bytes 4096` and `3072`; `motor` runs on
SPI with `--motor-settings`. Ask before wiring these four lines, with power
off, and check each for continuity:

| WeAct H723 | S3 aux devkit | Signal |
|---|---|---|
| PD0 | GPIO1 | Aux motor PWM (H723 input) |
| PD1 | GPIO2 | Aux motor DIR (H723 input) |
| PE7 | GPIO6 | Aux encoder A (H723 input) |
| PE8 | GPIO7 | Aux encoder B (H723 input) |

Declare them in `[boards.aux.motor_roles]` (the commented block in
[bench.example.toml](bench.example.toml)), on pins in no other table; the
H723 never drives them. Both cases are refused until all four are declared,
and the run's report records them as `motor_roles`. After the run, with the
layout restored and the aux channels closed, the script asks you to confirm
with a meter that the four pins read low.

```powershell
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport spi --case closed-loop --stack-bytes 3072 --out build/hil/m11-spi-closed-3072
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport i2c --i2c-hz 100000 --case closed-loop --out build/hil/m11-i2c100-closed-4096
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport spi --case motor --motor-settings <settings.json> --out build/hil/m11-spi-motor
```

The I2C recovery report records `bus_errors` and `unit_resets` with its
other I2C counters. SPI reports include `dma_errors`. For `reset` and
`reject`, `transition.baseline.verdict` records the HELLO baseline's
verdict. A device-complete baseline awaiting waveform evidence has verdict
`pending`.

### M11 H723 main with the F411 aux

For aux_controller Phase 9c (aux_controller/D-12) the F411 Black Pill takes the S3 aux's
place on the H723's SPI2 harness and its reset line; the S3 aux keeps its
I2C wires (PB8/PB9) for Phase 9d. The rules of the S3 setup above hold: the
board unloaded, the motor and driver supply off, the shared lock held, and
an ask before every rewiring, every flash and every run that drives pins.

Build and flash the F411 (with the H723's aux buses idle, as
[above](#stm32f411-aux-black-pill)), then run the bare case before rewiring:

```powershell
python tools/validate.py --only aux-f411
python tools/bench_fw.py f411
python host/test/aux_hil_bench.py --cli <cli> --main h723 --case bare --out build/hil/9c-bare
```

Then, with power off, move these lines from the S3 aux to the F411, and
check each for continuity, with no shorts between signals:

| WeAct H723 | F411 Black Pill | Signal |
|---|---|---|
| PB12 | PB12 | SPI NSS |
| PB13 | PB13 | SPI SCK |
| PB14 | PB14 | SPI MISO (F411 output) |
| PB15 | PB15 | SPI MOSI |
| PD10 | NRST | Aux reset, open-drain |
| GND | GND | Reference |

The H723's `aux_roles` stay as they are. In `[boards.aux]` replace `console`
with `board = "f411"`, the F411 entry (the commented line in
[bench.example.toml](bench.example.toml)). `aux_hil_bench.py --main h723` then:

- reads the aux console on the F411's CDC port, found from its UID serial,
  and finds it again after each aux reset;
- sends the F411's pins and timers in CONFIGURE (motor PA6/PA5 on TIM3,
  encoder PB6/PB7 on TIM4, servo PA8 on TIM1, unwired) and expects the F411
  in HELLO;
- names the F411 pins in its wiring prompts and records them in the report
  (`aux_board`);
- runs SPI cases at 10 MHz on the 1 kHz loop, and I2C cases on the F411's
  I2C image ([below](#m11-f411-aux-on-i2c)).

```powershell
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport spi --case steady --out build/hil/9c-spi-steady
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport spi --case hello --out build/hil/9c-spi-hello
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport spi --case reset --baseline build/hil/9c-spi-hello --out build/hil/9c-spi-reset
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport spi --case watchdog --out build/hil/9c-spi-watchdog
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport spi --case link-loss --out build/hil/9c-spi-link-loss
```

When `reset` asks for an aux reset, press the F411's NRST button; the CDC
port drops and comes back. The script reads the `aux link:`, `aux control:`
and `aux driver:` lines. The F411's driver line counts `transfers`,
`nss_falls`, `not_armed`, `rx_overrun`, `dma_err`, `spi_err`, `no_edge` and
`reply_busy`, and has no `stale_reply`: the F411 swaps the newest reply in
between exchanges (aux_controller/D-17).

For `closed-loop`, move the motor roles with power off:

| WeAct H723 | F411 Black Pill | Signal |
|---|---|---|
| PD0 | PA6 | Aux motor PWM, TIM3 CH1 (H723 input) |
| PD1 | PA5 | Aux motor DIR (H723 input) |
| PE7 | PB6 | Aux encoder A, TIM4 CH1 (H723 input) |
| PE8 | PB7 | Aux encoder B, TIM4 CH2 (H723 input) |

Fit a 10 kΩ pull-down to GND on each of the four lines (the Black Pill has
none; design §6.2). `[boards.aux.motor_roles]` keeps the H723 pins. After
the run the script asks for a meter check that the four lines read low.

```powershell
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport spi --case closed-loop --stack-bytes 4096 --out build/hil/9c-spi-closed-4096
```

`reject`, `request-cut` and `motor` on the F411 are deferred to Phase 12
([hardware checklist](../plans/hardware-checklist.md)).

### M11 F411 aux on I2C

For aux_controller Phase 9d the F411 also runs the aux link on I2C2 (PB10
SCL, PB3 SDA; aux_controller/D-18 to aux_controller/D-22), on the H723's I2C1 lines beside the S3 aux.
Each link is its own image (aux_controller/D-20): `spi`, `i2c` (400 kHz) and `i2c_100khz`.
The rules above hold: unloaded, supply off, the shared lock, an ask before
every rewiring, every flash and every run that drives pins.

Build every image, then flash the 400 kHz I2C image with the H723 on a
layout without `link.aux` (its aux buses idle):

```powershell
python tools/validate.py --only aux-f411
python tools/bench_fw.py f411 --image i2c
```

Opened, the console's boot line reads `transport=i2c node_id=0x30
straps=0x0 i2c_hz=400000`. Then, with power off, add these lines beside the
S3 aux, keeping the F411's SPI wires and its reset line from 9c, and check
each for continuity, with no shorts between signals. The S3 stays powered
whenever it is wired, since an unpowered S3 clamps the lines.

| WeAct H723 | F411 Black Pill | Signal |
|---|---|---|
| PB8 | PB10 | I2C SCL (2 kΩ to 3V3, shared with S3 GPIO5) |
| PB9 | PB3 | I2C SDA (2 kΩ to 3V3, shared with S3 GPIO4) |
| PD10 | NRST | Aux reset, open-drain (from 9c) |
| GND | GND | Reference |

**Straps.** The F411 answers at 0x30 plus PB0 (+1) and PB1 (+2): 0x30 with
both open, a jumper to 3V3 for each, set with the power off. The ROM
bootloader's 0x39 and the S3's 0x28/0x29 are clear of them.

With `[boards.aux] board = "f411"`, `aux_hil_bench.py --main h723
--transport i2c` takes the F411 at 0x30 by default (`--node` 0x30–0x33),
checks the boot line against the node and `--i2c-hz` before the run (a
100 kHz run needs the `i2c_100khz` image), names PB10, PB3 and NRST in its
wiring prompt and report, and asks for the F411's NRST button in
`i2c-abort`. The S3 stays on the bus, not configured on the main.

```powershell
python host/test/aux_hil_bench.py --cli <cli> --main h723 --case bare --out build/hil/9d-bare
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport i2c --case steady --out build/hil/9d-i2c-steady
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport i2c --case sda-held --out build/hil/9d-i2c-sda-held
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport i2c --case sda-release --out build/hil/9d-i2c-sda-release
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport i2c --case scl-held --out build/hil/9d-i2c-scl-held
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport i2c --case i2c-abort --out build/hil/9d-i2c-abort
```

At 100 kHz on the 50 Hz loop, flash `bench_fw.py f411 --image i2c_100khz`
(aux buses idle) and run `steady` and the four recovery cases with
`--i2c-hz 100000`; then flash the 400 kHz image again. For each strap
setting, run `peer` without its malformed part, which waits for Phase 12's
fixture (aux_controller/D-21); its absent address is the next strap address:

```powershell
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport i2c --i2c-hz 100000 --case steady --out build/hil/9d-i2c100-steady
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport i2c --case peer --node 0x31 --skip-malformed --out build/hil/9d-peer-31
```

The F411's driver line on I2C counts `requests`, `partial`, `rx_overflow`,
`rx_overrun`, `bus_release`, `berr`, `arlo`, `ovr`, `resets`,
`start_fallback` and `reply_busy`. On a clean bus `resets` grows by one per
exchange (the target resets I2C2 after each of its transfers, aux_controller/D-18) and
only `requests` with it; `steady` fails if `partial`, `rx_overflow`,
`rx_overrun`, `bus_release`, `berr`, `arlo`, `ovr` or `start_fallback`
grow. `bus_release` counts the 20 ms stuck-bus release (aux_controller/D-19).

### M11 F411 bootloader

For aux_controller Phase 10a the F411 starts from its own bootloader
(sectors 0–1, [target README](../aux_controller/targets/stm32f411/README.md#the-bootloader)),
one per bus: `boot_spi` in the SPI build folder, `boot_i2c` in the I2C ones.
`bench_fw.py f411` writes the bootloader, the app and its record (above).
The wiring and rules are those of the SPI and I2C sections above; flash with
the aux buses idle. A board that holds in its bootloader blinks its LED but
enumerates no CDC port; ROM DFU (BOOT0) still reaches it, and a full
`bench_fw.py f411` restores it.

- **`boot`** (B1, B2) asks for a power cycle and then an NRST press. After
  each it reads the app's boot line, checks the handoff (power-up: PORRSTF
  and no window; NRST alone: PINRSTF and the 200 ms window), and waits for
  `link.aux` to reach cyclic again. A software reset and an IWDG reset are
  not triggered by the case: the `hang` image (above) shows the IWDG one by
  hand.
- **`hold`** (B3) asks for `bench_fw.py f411 --no-record`, waits for
  `link.aux` to report `program = 1` with `AuxInBootloader` raised, checks
  the link stays down and ARM is refused, then asks for a full flash and
  checks the app's HELLO clears it. The events must carry a `BootloaderHold`
  record with the NoRecord reason (3).

```powershell
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport spi --case boot --out build/hil/10a-spi-boot
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport spi --case hold --out build/hil/10a-spi-hold
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport i2c --case boot --out build/hil/10a-i2c-boot
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport i2c --case hold --out build/hil/10a-i2c-hold
```

Both cases need the F411 as the aux and `--main h723`.

### M11 two aux on one I2C bus

The `pair` case (aux_controller/D-22) runs the F411 and the S3 aux on the H723's one
`bus.i2c` at 400 kHz on the 100 Hz loop: the F411 at its node with PD10 as
its reset, the S3 at `peer_node` with none, each with a servo on its own
unwired pin (F411 PA8, S3 GPIO8). The wiring is the table above with the
S3 on its I2C image at 0x28, and the F411 at 0x30. Name the S3 beside the
F411 in `[boards.aux]` (the commented lines in
[bench.example.toml](bench.example.toml)):

```toml
[boards.aux]
board = "f411"
peer_console = { usb_serial = "5A7B000002", role = "aux-peer-console" }
peer_node = 0x28
```

```powershell
python host/test/aux_hil_bench.py --cli <cli> --main h723 --transport i2c --case pair --out build/hil/9d-pair
```

In order, it checks:

1. **Both cyclic:** 10,000 exchanges on each node with no lost cycles, no
   `BusOverloaded`, no H723 overrun, and both consoles' driver counters
   clean (the F411's as in `steady`; the S3's `start_fallback`,
   `timeout_reloads`, `busy_timeouts`, `leftover`, `tx_empty` and
   `rx_overflow`).
2. **The bus budget:** the report records each node's automatic timeout and
   the packed estimate it allows; the waveform gives each node's measured
   exchange time (`f411_exchange_us`, `peer_exchange_us`), and their sum
   must fit half the loop period.
3. **Exchange starts:** `start_fallback` stays put on both aux, and each
   node's reply age stays within one loop period.
4. **Stuck bus with both on it:** the `sda-held` then the `scl-held`
   prompts; `BusRecovered` and a reopen each time, both nodes back to
   cyclic, no `BusFault` left.
5. **Partial read:** hold the F411's NRST across a few transfers (the S3
   node loses no cycles), then the S3's EN (the F411 node loses none), then
   tap SDA to GND a few times during traffic. A tap counts only in the
   F411's read phase, so the script asks for more taps, up to three rounds,
   until the F411's `partial` has grown; if it never does, the run is left
   pending. Both return to cyclic with no malformed reply over the next 500
   exchanges each.

A captured mid-reply cut waits for Phase 12's fixture
([hardware checklist](../plans/hardware-checklist.md#three-microcontroller-digital-fixture-phase-12)).

### M14 H723 UART host link

The WeAct H723's UART host link (multi_controller/D-169) runs on PD8 TX / PD9 RX (USART3)
through the main S3 devkit's CH343 port (COM3) while the fixture holds the
S3's EN low, so the S3 stays off the line ([plan](https://github.com/drivelinkorg/drivelink_v2/blob/f0c5c8e3bb344d2e952cfb626973403302a96673/plans/multi_controller/phase-m14.md),
Part 2). The H723 stays unloaded with the motor and driver supply off; hold the
shared lock. The H723 drives PD8 and the fixture drives the S3's EN: ask
before every run and before every flash.

Build the H723 app, the CLI and `link_probe`:

```powershell
python tools/validate.py --only fw-h723 host-win
```

Flash the normal image (`bench_fw.py h723`) and check it on USB (COM10 on
this PC). Then, with power off, fit three jumpers and check each for
continuity:

| WeAct H723 | S3 devkit header | Signal |
|---|---|---|
| PD8 | GPIO43 | H723 TX → CH343 RXD |
| PD9 | GPIO44 | CH343 TXD → H723 RX |
| GND | GND | Reference |

The S3's own UART0 pins are high-impedance while EN is held low, so only the
H723 drives the CH343's RXD. Declare `[boards.h723.uart_link]` in
`bench.local.toml` (the commented block in [bench.example.toml](bench.example.toml))
with the CH343's port. `h723_uart_bench.py` holds the H723 and S3 board locks
and the fixture lock, and holds the S3's EN low for the whole run. The S3's
GPIO43 (U0TXD) and the H723's PD8 share one net, so each run starts and ends
on the H723's confirmed USB link: the UART steps first switch it to the UART,
and at the end, pass or fail, the script returns it to USB before EN is
released. If that fails, the script stops and asks you to remove the PD8/PD9
jumpers first. The fixture releases EN whenever the script exits, so never
run it where nobody can answer:

```powershell
python host/test/h723_uart_bench.py --confirm-pins --steps b2,b3,b4,b7 --out C:\hil\state\m14-bench-<date>
python host/test/h723_uart_bench.py --confirm-pins --steps b5 --baseline <normal app .bin> --candidate <candidate .bin>
python host/test/h723_uart_bench.py --confirm-pins --steps b6,b8
```

- **b2:** an unconfirmed USB→UART switch reverts to USB with `LinkReverted`;
  a confirmed one (`link_probe --transport uart --follow serial://COM3`)
  sticks.
- **b3:** GET_INFO says `uart`; `time_smoke.py` passes idle and with traffic.
- **b4:** every link rate confirms and survives a reboot; an unconfirmed one
  reverts in 30 s.
- **b5:** `ota_smoke.py` over the UART.
- **b7:** every task keeps more than 1 KiB of stack; the heap is recorded.
- **b6:** the K1 recovery gesture. The script asks you to hold K1, press and
  release RESET, and release K1 within 1.5 s (the LED blinks at 2 Hz). Unconfirmed,
  the board returns to the UART after 120 s; confirmed on USB, USB becomes the
  confirmed link.
- **b8:** USB is the confirmed link; after EN is released (the locks still
  held), the S3 answers on COM3 again.

Afterwards remove the jumpers, take `[boards.h723.uart_link]` out of the
inventory and leave the H723 on the confirmed USB link with its saved layout,
disarmed. The report is `h723-uart-bench.json` in `--out`.
