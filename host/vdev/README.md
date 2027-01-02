# drivelink-vdev

A virtual device: the firmware
[core](../../firmware/components/core/README.md), its command link and its diagnostics on the native
[core_os](../../firmware/components/core_os/README.md) backend, with mock
modules ([mod_mock](../../firmware/components/mod_mock/README.md)), simulated
aux controllers, and the real motor, encoder, servo, `bus.spi`, `bus.i2c` and
`imu.i2c` modules over simulated hardware ([Models by board](#models-by-board)).
Host integration, GUI, agent and ROS checks use it in
place of a board.

## Run

```sh
drivelink-vdev [--state DIR] [--port PORT | --pty] [--board ID] [--device-id HEX]
               [--image NAME] [--psram none|quad|octal|not-found] [--link-trial-ms N]
               [--allow-crash] [--fail-writes-after N] [--test-setting]
               [--scenario-file PATH] [--safe-mode]
```

| Option | Effect |
|---|---|
| `--state DIR` | State directory (default `vdev-state`); see [Persistence and crashes](#persistence-and-crashes) |
| `--port PORT` | Loopback TCP port (default 8765; 0 picks an ephemeral port). Prints `READY tcp://127.0.0.1:PORT` |
| `--pty` | Linux only: serve a raw PTY instead of TCP. Prints `READY serial:///dev/pts/N` |
| `--board ID` | Main-board profile: `esp32s3_devkit` (default) or `weact_mini_stm32h723`. It sets the reported identity, the loops, the pin checks and the link policy |
| `--device-id HEX` | Device ID, 1 to 16 bytes of hex (default `02444c000001` on the S3 board, `02444c000004` followed by six zero bytes on the H723 board), stable across reboot and reset; use distinct IDs to simulate several boards |
| `--image NAME` | Image name GET_INFO reports, 1 to 16 printable ASCII characters (default `esp32s3` on the S3 board, `stm32h723` on the H723 board) |
| `--psram none\|quad\|octal\|not-found` | PSRAM the simulated boot found (default `octal` on the S3 board, `none` on the H723 board); it sets the [pin groups](../../docs/protocol/core.md#system-family-1) the core keeps closed and GET_INFO reports |
| `--link-trial-ms N` | Length of every [link trial](../../docs/protocol/core.md#link-settings-and-trial) instead of 30 s and 120 s; at most 120000 |
| `--allow-crash` | Enables the core's bench-only crash and BenchStall operations (default off) |
| `--fail-writes-after N` | Fails persistent KV writes after N successful operations, for save and recovery tests |
| `--test-setting` | Adds one test-only `reboot_required` system param, `test.setting` (0:0:32512, u16, 1..100, default 10), for the pending-settings tests |
| `--pc-clock` | Runs on the PC's clock, which doesn't wait for the loops; see [Desktop timing](#desktop-timing) |
| `--core-version 12` | The image that vdev starts with speaks core v12 and diag v3, as v0.2.0 to v0.3.2 did. An uploaded image speaks the current versions, and a rollback brings v12 back. ESP32-S3 board only |
| `--update-loses-config` | An uploaded image can't read the saved layout, as after a downgrade across a layout format: it starts with the factory layout and reports `ConfigLoadFailed`. A rollback brings the layout back. Within one run of vdev only |
| `--scenario-file PATH`, `--safe-mode` | GUI test controls; see [Scenario controls](#scenario-controls) |

None of these options affect hardware firmware.

**From the repository,** `dev.py` builds vdev and starts it, and sends it
[scenario actions](#scenario-controls) from another terminal:

```sh
python tools/dev.py vdev --board weact_mini_stm32h723            # any option above; --help lists them
python tools/dev.py scenario --board weact_mini_stm32h723 fault  # to the vdev of that board
python tools/dev.py scenario imu-motion -0.5                     # without --board: esp32s3_devkit
python tools/dev.py vdev --reset                                 # remove all of build/dev/vdev/ (--board: one state)
```

`dev.py vdev` passes every option on (simulation/D-55) and fills in three that are left out:

| Left out | Default |
|---|---|
| `--state` | `build/dev/vdev/<board>`, with `esp32s3_devkit` when no board is named |
| `--port` | 8765; nothing with `--pty` |
| `--scenario-file` | `scenario` in the state folder. A file left over there is removed before the start |

`dev.py scenario` finds the file by the same rule: give it the vdev's `--board`, `--state` or
`--scenario-file`. It prints vdev's answer, with the reported lines for `stats` and
`aux-outputs`, and exits with 1 when vdev refused the action or no vdev answered.

## Module types

vdev registers the types of the main-controller targets
([module_catalog](../../firmware/components/module_catalog/README.md)) and `bus.sim`. The
[target manifest](../../tools/handbook/target_types.yaml) records the expected
factory list, and the host integration test checks the full list through
`cli types` under both main-board profiles.

| Types | Backend |
|---|---|
| `actuator.mock`, `feedback.mock`, `fusion.mock` | `mod_mock`, with plant parameters: deadband, saturation, optional one-tick delay, seeded encoder noise |
| `controller.cascade_pid` | The real controller |
| `actuator.pwm_dir`, `feedback.quadrature`, `actuator.servo_pwm` | The real modules; see [Models by board](#models-by-board) |
| `bus.spi` | The real module; see [Simulated SPI auxes](#simulated-spi-auxes) |
| `bus.i2c`, `imu.i2c` | The real modules; see [Simulated I2C sensors](#simulated-i2c-sensors) |
| `bus.sim`, `link.aux`, `actuator.aux_pwm_dir`, `feedback.aux_quadrature`, `actuator.aux_servo_pwm`, `controller.aux_cascade_pid` | The real modules on simulated aux controllers; see [Aux controllers](#aux-controllers) |

**Pin drive.** vdev records the drive level of each pin (`src/pin_drive_sim.cpp`). It writes a
stderr line such as `vdev: pin 4 drive low` when a level isn't the pin's default or changes
later, so a run with `auto` settings writes none. The reset line's lower default on the H723
counts as a default of every pin there: a pin opened at `low` writes no line on that board.

## Models by board

The hardware below the real modules follows vdev's board (`--board`): the ESP32-S3's MCPWM, PCNT, LEDC, I2C and SPI
units as ESP-IDF v5.5.2 and DriveLink's drivers hand them out, or the STM32H723's timers and buses. That covers which
units and pins there are, who may share them, how a duty or a clock is rounded, and the driver's error codes.

- [`src/model_rules.hpp`](src/model_rules.hpp) lists every rule with its source. `host/test/test_vdev_models.cpp` and
  `test_vdev_spi.cpp` (CTest `host-vdev-models`) have a case for each.
- On the H723 the motor and servo adapters, the pin lookup and the arithmetic are the firmware's own code; only the
  registers below are simulated.
- The HIL suite runs its bench cases on vdev as either main, and a parity case holds the models against the boards
  ([cases on vdev](../test/hil/README.md#cases-on-vdev)).

## What runs

- **Core services**, generated definitions and loop threads are the real ones,
  including the factory layout, safe mode, arming, heartbeat and command
  monitor, mock emergency force, capture, the per-loop test generator and core
  events. Safe mode starts no loop threads.
- **Command link.** The device's own `Link` and `CoreLink` receive the frames, queue and run the
  commands, and send replies, events, streams, status and time replies (simulation/D-34). Around them
  vdev has:

  | Source | Holds |
  |---|---|
  | `src/link_port.*` | The byte transport between `Link` and the TCP client or PTY, over bounded buffers |
  | `src/frame_faults.*` | The scenarios that lose or hold frames, and the counts of `stats` |
  | `src/older_core.*` | `--core-version`: rewrites the frames of an update to the older version's layout (distribution/D-44). Other replies get only its version number |
  | `src/config_task.*` | The command task: `slow`, the way out at a reboot, and the test trace |
  | `src/file_trace.*` | `slow-writes` and the trace of the files that vdev writes and erases |
  | `src/core_link_platform_vdev.*` | Identity, bench crash and the ROM loader |
  | `src/diag_platform_vdev.cpp`, `src/diag_platform_config.hpp` | The diagnostics' clock, reset reason, version, error categories and queue sizes |

- **ROM loader.** vdev has none. It accepts `reboot-to-loader`, answers it and ends with exit code 87
  (simulation/D-59). The next start doesn't count that as a crash.
- **Link settings**, the trial, its timeout and LINK_CONFIRM are stored in the
  state directory like on a device.
- **Versions.** Core v15, time v1 and diagnostics v4, or what `--core-version` says.
- **Diagnostics.** The device's own [diag](../../firmware/components/diag/README.md) keeps the slots and the
  record queue, and its `Reporter` sends the events and answers the queries, with the boards' queue
  sizes (16 records, 2 queries). Its state is cleared at each boot, because all boots share one process.
- **Reset reason.** 4 (panic) after a [simulated crash](#persistence-and-crashes), otherwise 0
  (unknown) (simulation/D-79). A raw error other than 0 has the category fail.
- **CPU load** reports 255 (unavailable).
- **Time requests** are answered as on a device; see the
  [time contract](../../docs/protocol/time.md).
- **Real-time guard** violations in loop, controller and mock ticks are counted
  and reported on stderr.

## Aux controllers

`bus.sim` is the simulated aux bus
([mod_bus](../../firmware/components/mod_bus/README.md)). Each `link.aux` node
on it gets a simulated aux: the aux firmware's own common code on a built-in
ESP32-S3-like board (GPIO 1..18). The node and the aux types
([mod_aux_link](../../firmware/components/mod_aux_link/README.md)) run as on a
device.

- **Link.** The simulated peers exchange aux link v4 and use a matching
  simulated board ID and hash. Both sides report vdev's own firmware version, so
  the link comes up. A simulated OTA of vdev doesn't change it.
- **Updates.** Each aux boots a factory image from RAM flash and takes
  [aux updates](../../docs/protocol/aux-update.md) like an F411: MCU 1, image
  `sim_spi` for board 0xF010 or `sim_i2c` for 0xF011
  (`aux_update_smoke.py` builds such images).
- **Faults.** `present_mask` on `bus.sim` makes an aux vanish and come back
  freshly booted; `loss_permille` drops exchanges.
- **Units.** Set a `unit` for each motor, encoder and servo, and an
  `ledc_timer` for each servo. A combined controller takes both `motor_unit` and
  `encoder_unit`.

**Plant.** On each simulated aux the k-th encoder channel follows the k-th motor channel
([Plant](#plant)):

- Channel order is the order the aux instances started, which is layout order. A
  channel the aux opened and then closed keeps its place.
- A count the plant did not write (a freshly booted aux) restarts it from that
  count, at rest.
- `controller.aux_cascade_pid` uses a combined motor and encoder channel. Its
  encoder follows that channel's own motor, and the aux's simulated control
  deadlines run between bus exchanges, so the same plant exercises the
  controller over a slower I2C connection.

`host/test/aux_smoke.py` drives it end to end; the CTest `host-hil-vdev-aux` runs
it.

## Simulated SPI auxes

Every chip select of the real `bus.spi` has an aux (`src/spi_master_sim.cpp`), attached from the start: the aux
firmware's own common code on the aux board that goes with the main, since the link refuses any other
(simulation/D-63).

| Main (`--board`) | Aux board |
|---|---|
| `esp32s3_devkit` | `esp32s3_aux_devkit_spi` |
| `weact_mini_stm32h723` | `weact_blackpill_f411_aux_spi` |

- **Link.** Its node id is the number of the chip select, and it reports vdev's own firmware version, so the link
  comes up. It listens in SPI mode 0.
- **Bus.** Units, chip selects, the real clock and the driver errors are those of the board. A transfer takes its
  bytes' time at that clock, after those queued before it.
- `spi-unplug` takes an aux away: the bus then reads zeros. `spi-replug` brings a fresh one.

## Plant

`src/motor_plant.cpp`, a 1 kHz thread that vdev's time waits for, turns every encoder with the motor that belongs to it, as a
first-order motor of 2880 counts/s at full duty (2 rev/s at 1440 counts/rev) and a 0.1 s time constant.

- **On the main's own pins** the k-th encoder follows the k-th motor, in the order in which they
  opened. One that closes and opens again within a boot keeps its place.
- **A motor's duty** is what its pins show: 0 while a force holds the output low, and backwards while
  DIR is high.
- `motor-unplug` detaches a motor from its encoder, whose count then stands still.
- `motor-noise` makes the encoder readings of moving and resting motors jitter, here and on the auxes.
- Servo pulses have no plant.

## Simulated I2C sensors

vdev runs the real `bus.i2c`
([mod_bus](../../firmware/components/mod_bus/README.md)) and `imu.i2c`
([mod_imu_i2c](../../firmware/components/mod_imu_i2c/README.md)) over its own
I2C master (`src/i2c_master_sim.cpp`, imu_i2c/D-39).

**Sensors.** Every I2C unit of the board (0 and 1 on the S3, 1 to 5 on the H723) hosts four, each
with its own registers (imu_i2c/D-40):

| Address | Sensor |
|---|---|
| 0x28, 0x29 | BNO055 |
| 0x68, 0x69 | MPU6050 |
| Any other | NACKs |

- **Motion.** All of them follow one motion: a constant yaw of 0.1 rad/s about
  +z, with gravity on +z. `imu-motion` changes the rate.
- **Noise.** None by default. `imu-noise` gives every sensor its own noise on gyro and accel, a constant gyro offset
  and a slow drift of it, from the figures of its datasheet
  ([i2c_sim](../../firmware/components/i2c_sim/README.md#noise)).
- **Calibration.** The BNO055's levels read 0 until its offsets are written, as
  `calibration_apply` or a saved calibration at start does, then 3
  (imu_i2c/D-41).
- **Power.** The sensors power on when vdev starts and keep their state across
  REBOOT, as sensors do when the MCU resets; a new process powers them on again.
- **Missing sensor.** Make one with `i2c-unplug`.

**Bus behavior**

- Units, pins and error codes are those of vdev's board (`--board`): on the H723 a pin must have the
  function on the unit.
- A NACK reaches `bus.i2c` as a transfer abort and a timeout as a timeout. Lines held low end a
  transfer with an abort on the S3 and with a timeout and a unit reset on the H723. The latter is an
  assumption: the driver reports an abort if the unit sees a lost arbitration instead. A simulated
  timeout returns at once.
- `bus_master::sleepMs` and the sensors run on vdev's [device time](#desktop-timing), which goes on across a
  REBOOT (the core's boot clock restarts there). The BNO055 driver's
  400 ms start wait and its mode switches (19 ms into CONFIG, 7 ms out)
  pass in it: each BNO055 instance adds about half a second to a boot.

## Transport

- **One client** owns the device at a time; extra TCP connections are closed. A
  PTY keeps its slave open across CLI invocations and reboots.
- **The next TCP client** is served once the device has taken in what the last one sent and has
  ended the command it was running. Commands of the lost client that still wait in the queue don't run. Capture and test generator
  events that end without a client are lost.
- **A lost USB link disarms.** The H723 profile runs its USB link unless the settings say UART. When its
  TCP client goes, vdev disarms at once with the reason Watchdog and records `core.UsbLinkLost`, as the
  board does when the cable is pulled (simulation/D-60). On a UART link, and so on the S3, nothing sees
  the loss, and the command watchdog disarms.
- **Baud and pins.** A PTY carries bytes whatever its rate is, and has no pins.
  vdev therefore drops every byte in both directions while the client's termios
  rate is not the running `link.baud`, or the running pins are not the ones the
  simulated wires are on (the board's factory UART pins at start, 43/44 on the
  S3; the scenario `wires` moves them). Over TCP the link settings work and
  change nothing about the traffic.
- **A client that doesn't read** fills vdev's buffers. The link then drops a reply after 200 ms, counts
  it, and skips streams, as on a device. The connection stays.
- **REBOOT** takes effect once its reply is written, even if the client closes first. If nobody reads the
  reply for about a second, the reboot is cancelled. Otherwise the link and the core are rebuilt, and loops, boot clock and
  diagnostics reset. Commands that wait behind REBOOT are lost, as on a device.
- **Boot event.** A client on a PTY that stays over a reboot gets it. Over TCP, and on a PTY when vdev itself
  starts, vdev loses it (simulation/D-75): a client takes a Boot event for a reboot and gives up its open requests.
  The H723 on USB does send it to the first client after a boot, whose open requests then fail.
- **Diagnostic events** wait while no client is there. After one connects they can take 100 ms and a poll
  (`diag.poll_ms`) to arrive, as on a device.
- **REBOOT over TCP** then disconnects gracefully: vdev sends FIN, discards
  further input (frames pipelined behind REBOOT are lost, as on a device) and
  closes when the client closes or after one second. A new client can connect
  during that second. A plain close with unread input would send RST, which on
  Windows discards the client's unread reply.

## Scenario controls

These are native test controls, not wire operations; without the options below
vdev behaves normally.

- `--safe-mode` seeds the crash counter before boot so the real core enters safe
  mode.
- `--scenario-file PATH` polls a local control file. Replace its content with
  one line, `<sequence> <action>`, using an increasing unsigned sequence; an
  already consumed sequence is ignored. For example, write `1 fault`, then
  replace it with `2 fault-clear`. An action that ran prints
  `SCENARIO <sequence> <action>`. An unknown action, or one whose arguments vdev
  can't use or read in full, does nothing and prints `REFUSED <sequence> <action>: <reason>`.
- **`PATH.answer`** gets the same line first, in place of the last one. A sender that
  doesn't own vdev's output reads it there and skips an answer with another sequence
  (simulation/D-56). `send()` in [`bench.scenario`](../test/bench/README.md#scenarios) does all of this.

| Action | Effect |
|---|---|
| `fault`, `fault-clear` | Raise/clear the real `core.LoopStalled` condition for loop 0; acknowledgement still uses the real core service |
| `stall`, `resume` | Lose every frame in both directions, or stop that, while the core keeps running |
| `slow N` | Hold each core command back until it is N ms old (0..1000). The command task waits with it, and so do status, events and group streams. DISARM, time and diagnostic queries keep running, and an ARM that a DISARM passed is refused with `Busy/DisarmRaced`. Eight commands wait; the next is refused with `Busy/StagingBusy`, as on a device |
| `slow-writes N` | Every file write and erase takes N ms longer (0..3000; 0 ends that), as on a busy disk. A SAVE writes several files on the command task |
| `reboot` | Rebuild the core, closing TCP or retaining the PTY and emitting Boot |
| `drop-config-reply N` | Suppress the Nth following CMD_CONFIG reply after the real mutation, once (0 disables, maximum 32) |
| `drop-set-reply N` | Suppress the Nth following PARAM SET reply after the real mutation, once (0 disables, maximum 32) |
| `drop-disarm N` | Ignore the next N fast DISARM requests, including their replies (maximum 32) |
| `drop-arm-reply N` | Suppress the reply of the Nth following ARM that is accepted, once (maximum 32); a refusal is answered and not counted |
| `drop-reboot N` | Ignore the next N SYSTEM REBOOT requests: neither applied nor answered (maximum 32) |
| `drop-aux-update N` | Ignore the next N AuxUpdate requests of any kind: neither applied nor answered (maximum 1000; 0 answers again) |
| `drop-action-reply N` | Suppress the Nth following ACTION RUN reply after the action ran, once (maximum 32) |
| `drop-confirm N` | Ignore the next N LINK_CONFIRM requests: neither applied nor answered (maximum 32) |
| `drop-confirm-reply N` | Suppress the Nth following LINK_CONFIRM reply after applying it, once (maximum 32) |
| `wires TX RX` | Move the simulated wires of a PTY to these GPIOs |
| `loop-stall LOOP MS` | Stall one tick of a running loop for 1..10000 ms (the bench stall, without its wire gate), so its sources age |
| `stats` | Write `PATH.stats`: received prefix/value command-frame counts, fast DISARM, REBOOT, ACTION RUN, LINK_CONFIRM and PARAM SET request counts, configured command group IDs/loops/widths |
| `imu-motion RATE` | Set the yaw rate of every simulated IMU to RATE rad/s (0 at rest, at most ±20); the yaw stays continuous |
| `imu-noise SCALE [SEED]` | Noise, gyro offset and drift of every simulated IMU at SCALE times the figures of its datasheet (0 to 10; 0, the default, is off), the same for the same SEED (default 1) |
| `i2c-fail UNIT ADDR nack\|timeout N` | Fail the next N (0 to 1000) transfers to ADDR on I2C unit UNIT with a NACK or a timeout; ADDR in decimal or `0x` hex |
| `i2c-unplug UNIT ADDR`, `i2c-replug UNIT ADDR` | Unplug the sensor at ADDR (every transfer NACKs), or plug it back in: it powers on again, as a fresh sensor |
| `imu-reset UNIT ADDR` | A spontaneous reset of the sensor at ADDR: an MPU6050 goes back to sleep, a BNO055 back to CONFIG with calibration levels 0 (it answers again 650 ms later) |
| `i2c-hold UNIT on\|off` | Hold SDA low on unit UNIT: every transfer fails and the master reads SDA low; `bus.i2c`'s line clearing (nine clocks) frees it, as `off` does |
| `motor-unplug K\|all`, `motor-replug K\|all` | Detach the K-th motor (from 0) on the main's own pins from its encoder, or attach it again. Works before a layout has the motor, and holds across REBOOT |
| `motor-noise COUNTS [SEED]` | Put every encoder reading of the plant off by up to COUNTS (0 to 1000; 0 for exact counts), at random but the same for the same SEED (default 1) |
| `spi-unplug UNIT SLOT\|all`, `spi-replug UNIT SLOT\|all` | Take the aux on chip select SLOT (0 to 3) of SPI unit UNIT away, or bring a fresh one; `all` in place of both numbers takes every one. Works before a layout has the bus, and holds across REBOOT |
| `aux-outputs NODE` | Write the PWM magnitude and driver enable of each of the first two open simulated aux channels to `PATH.stats`, one channel per line |

The `stats` counters let GUI tests prove they sent no input value frames and did
not adopt another owner's groups. The GUI scenario runner
`host/gui/tests/scenarios.py` creates isolated temporary state and control files
and never sends these injections to a supplied physical endpoint; see the
[GUI README](../gui/README.md).

## Persistence and crashes

**State directory**

- Only one process can own it; an OS-level lock is released on exit.
- `kv/<namespace>.<key>.blob` holds each KV blob, written through the native
  [file store](../../firmware/components/core_os/README.md) by flushed temporary
  file and atomic replace. Temporary files left by a kill are ignored.
- The core's A/B generation commit preserves the previous complete configuration
  if the process dies mid-save. This models process termination and host
  filesystem durability, not a physical storage device on power loss.
- Without a state directory attached, native unit tests keep the in-memory store
  with its deterministic failed and torn-write injection.

**Crash counter.** `boot.state` stores the crash counter and a running marker
with version and checksum.

- A kill or abort without orderly shutdown, including Windows `TerminateProcess`
  in test cleanup, counts as a crash on the next start. SIGINT and SIGTERM shut
  down cleanly on Linux. REBOOT and EXIT_SAFE_MODE are not crashes.
- Three consecutive crash resets enter safe mode; the 30-second clear timer
  updates the file too.
- Do not delete or edit `boot.state` while vdev runs; malformed boot metadata
  fails startup.

## Test environment

Every host CTest sets these ([`TestEnv.cmake`](../cmake/TestEnv.cmake)), however
ctest is run.

| Variable | Effect |
|---|---|
| `DRIVELINK_VDEV_NO_SYNC=1` | Keeps the atomic replace but skips the flushes for every file vdev writes: KV blobs, `boot.state` and the OTA metadata in `ota.bin`. State still survives a killed process, not an OS crash. A flush per blob made SAVE outlast the host's 1.5 s request deadline on Windows CI runners |
| `DRIVELINK_VDEV_TEST_TRACE=1` | Writes stderr lines on the way of a SAVE, for a file write or erase that takes 100 ms or more, and when vdev disarms or enters Fault |
| `DRIVELINK_VDEV_TEST_PRIORITY=1` | Set on Windows only: moves normal-priority vdev processes to above-normal, which gives the request threads earlier CPU time under load while they use the core's usual deadlines. The loops and the safety monitor always run at time-critical priority on Windows (ci_gate/D-21) |

The lines of a SAVE. `late` and the `file` lines can come between any others:

| Line | Written | Fields of its own |
|---|---|---|
| `vdev SAVE start` | Before the first pass of the command task since the request arrived from the client. The pass that takes it can be a later one | |
| `vdev SAVE entered`, `vdev SAVE left` | At the start and the end of `Core::save()` | `save_us`, `result` and `detail` in the second |
| `vdev file write running`, `vdev file erase running` | Once for each file that has taken 0.5 s and isn't done, in a SAVE or not | `file_us` until now, `in_save` (1: a SAVE's own), `file` |
| `vdev file write slow`, `vdev file erase slow` | After a file that took 100 ms or more, in a SAVE or not | `file_us`, `in_save`, `result` (0: done), `file` |
| `vdev SAVE late` | Once for each SAVE that is not answered 1 s after vdev read it | `wait_us`; `device_us`, by how much the device's time went on meanwhile; `passes` of the command task since then; `file_us`, how long the file that the SAVE is at has taken, 0 between two; `files_us`, all files of the SAVE that began last |
| `vdev SAVE end` | After the pass that answered | `dispatch_us`, the longest pass of the command task |

What a SAVE that a test gave up on shows:

| Trace | Where it was lost |
|---|---|
| `entered` without `left`, and `in_save=1` in a `file` line or a large `files_us` in `late` | In the SAVE's files: the disk |
| `entered` without `left`, a small `files_us` in `late` | In `Core::save()` itself |
| No `entered`, `passes` grows by hundreds | The request, between the link and the command task's queue |
| No `entered`, few `passes` | The command task got no turn or is still at an earlier command. With a small `device_us` the [clock](#desktop-timing) stood still |
| `left` without `end` | The reply, between the command task and the link's buffer |
| `end` | The reply was in the buffer: vdev's main thread, which puts it on the socket, the connection or the host |
| No line of the SAVE | vdev didn't read the request: it never arrived, or the main thread was blocked or got no CPU time |

- `late` comes 1 s after vdev read the request, and the host gives up 1.5 s after it sent it. Without a `late` line vdev
  read it late or was killed early, so the table's rows with `late` can't be told apart.
- The trace counts the answers and doesn't match them to requests. With several SAVEs in flight on one connection, one
  that is never answered can show as a later one.

Reading a line:

- All but the `file` lines and `SAVE late` have the device time, arm state, disarm reason, per-loop overrun counts and
  `max_tick_gap_us`, the longest time since the previous line that the command
  task did not run. A SAVE that waited before its dispatch shows a long gap.
- Durations are on the PC's time, `t_us` and `device_us` on the device's.
- The test fixtures include stderr in failure output.

## OTA simulation

The real core OTA service runs on a native two-slot backend. `ota.bin` in the
state directory stores checked slot and build identities and boot state.

- **Identity.** A fresh baseline uses the compiled source build ID,
  zero-extended to the simulated full hash. A candidate's descriptor supplies
  its simulated identity and version, while GET_INFO keeps the `-vdev` suffix so
  hardware-only preflights still refuse.
- **Commit.** FINISH only prepares; an explicit SYSTEM REBOOT commits after its
  reply is written. While that after-reply action is queued, later core commands
  get `Busy/StagingBusy`; fast DISARM and time stay available.
- **Failure.** A failed drain or cancelled queue cannot commit, and a failed
  select keeps the service gated for STATUS-based recovery. Corrupt metadata
  fails closed.
- **Restarts.** Pending boot, confirmation and next-reset rollback survive soft
  and process restarts; uploaded bytes and handles do not.

See the
[OTA simulator notes](../../docs/protocol/ota.md#partition-table-and-simulator)
and the [host OTA campaign](../README.md#bare-board-regression).

## Desktop timing

- **Timer.** On Windows, vdev requests 1 ms timer resolution before starting the
  core and releases it after all core threads stop; startup fails if Windows
  refuses. The loops, the safety monitor and the plant wait on
  high-resolution timers of their own
  ([native backend](../../firmware/components/core_os/README.md#scheduling-and-callback-lifetime)),
  so a loop runs at its set rate up to 1 kHz. Scheduling is still not real-time;
  period accounting, overruns and all control and safety rules are the core's.
- **A clock that waits.** A busy PC can pause vdev for over 100 ms, and the safety monitor disarms when a
  loop misses three periods plus 5 ms. vdev's time therefore stops at the next deadline of a loop, the
  monitor or the [plant](#plant) until that body has started
  ([rule](../../firmware/components/rtos_util/README.md#device-time-in-the-native-backend)). A pause is slower
  time, not a stall, and the overrun counters stay at 0. A pause past 20 ms leaves vdev's time behind the PC's for good.
  A shorter one is caught up in a jump.
- **Time pings.** From the arrival of a ping until its reply has its stamps, no more of vdev's time goes by than of the
  PC's; the lag from before is caught up afterwards (simulation/D-109). Else the device could seem to take longer than the
  whole round trip, and the host's clock model refuses such a sample. That can still happen to a ping answered after more
  than 20 ms, and to one of several that overlap, since the first reply ends it for all; libdrivelink sends one at a time. A malformed
  ping gets no reply and delays the catching up for 20 ms. A sample is off by vdev's lag at its arrival, on a busy PC by about half a millisecond.
- **What still counts as late.** `loop-stall`, BenchStall and a loop's own waits. The command watchdog runs in
  vdev's time, so a host program that is late while vdev runs on time still lets it expire. A loop that hangs
  without reading the clock stops vdev's time for 3 s; then it goes on, and the monitor disarms.
- **What doesn't.** A tick that only computes for long: its run time reads as a quarter of its period at the most, so
  `LoopOverBudget` needs a tick that waits or stalls.
- **A command right after ARM can be lost.** While time stands still, both can carry the same microsecond, and the core takes only
  commands from after ARM. A program that sends a value once waits for a frame whose device time is later than ARM first
  (`smoke_safety_firmware.py`); one that repeats its commands doesn't notice (simulation/D-90).
- **On the PC's time:** the sockets, `slow` and the test trace's durations. `--pc-clock` puts all of vdev there.
- **Test rates.** The HIL cases run at the rates of the boards. Deterministic native tests cover exact timing.

## Limits

vdev cannot:

- make a UART fail to open on a link;
- recover or update an aux on `bus.spi` (`bus.sim` does both), or host an aux on `bus.i2c`;
- free a held I2C line by itself, as ESP-IDF may on the S3 when it finds the bus busy; only `bus.i2c`'s line clearing does;
- follow the H723's shorter time from an I2C call to the START: `kI2cCallToRequestUs` is one constant, the S3's;
- establish ESP image execution, eFuse compatibility, flash timing or power-loss
  behavior;
- exercise the Task WDT panic reset; a native BenchStall exercises only the
  monitor.

Those checks need the bare board; see the
[bench instructions](../../docs/bench.md).
