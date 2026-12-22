# drivelink-vdev

A virtual device that runs the firmware [core](../../firmware/components/core/README.md) on the native [core_os](../../firmware/components/core_os/README.md) backend with [mod_mock](../../firmware/components/mod_mock/README.md), and the real `bus.i2c` and `imu.i2c` over simulated I2C sensors ([i2c_sim](../../firmware/components/i2c_sim/README.md)). It has no other hardware drivers. Host integration, GUI, agent and ROS checks use it in place of a board.

## Run

```sh
drivelink-vdev [--state DIR] [--port PORT | --pty] [--allow-crash] [--device-id HEX12] [--fail-writes-after N] [--scenario-file PATH] [--safe-mode] [--test-setting] [--link-trial-ms N] [--image NAME] [--psram none|quad|octal|not-found]
```

| Option | Effect |
|---|---|
| `--state DIR` | State directory (default `vdev-state`); see [Persistence and crashes](#persistence-and-crashes) |
| `--port PORT` | Loopback TCP port (default 8765; 0 picks an ephemeral port). Prints `READY tcp://127.0.0.1:PORT` |
| `--pty` | Linux only: serve a raw PTY instead of TCP. Prints `READY serial:///dev/pts/N` |
| `--device-id HEX12` | Device id (default `02444c000001`), stable across reboot and reset; use distinct ids to simulate several boards |
| `--allow-crash` | Enables the core's bench-only crash and BenchStall operations (default off) |
| `--fail-writes-after N` | Fails persistent KV writes after N successful operations, for save and recovery tests |
| `--scenario-file PATH`, `--safe-mode` | GUI test controls; see [Scenario controls](#scenario-controls) |
| `--test-setting` | Adds one test-only `reboot_required` system param, `test.setting` (0:0:32512, u16, 1..100, default 10), for the pending-settings tests |
| `--link-trial-ms N` | Length of every [link trial](../../docs/protocol/core.md#link-settings-and-trial) instead of 30 s and 120 s |
| `--image NAME` | Image name GET_INFO reports (default `esp32s3` on the S3 board, `stm32h723` on the H723 board) |
| `--psram none\|quad\|octal\|not-found` | PSRAM the simulated boot found (default `octal` on the S3 board, `none` on the H723 board); it sets the [pin groups](../../docs/protocol/core.md#system-family-1) the core keeps closed and GET_INFO reports |

None of these options affect hardware firmware.

## What runs

The [target manifest](../../tools/handbook/target_types.yaml) records the
expected factory list. The host integration test checks the full list through
`cli types` under both main-board profiles.

- The real core services, generated mock definitions and loop threads, including the factory layout, safe mode, arming, heartbeat and command monitor, mock emergency force, capture, the per-loop test generator and core events. There is no host-specific module table.
- `mod_mock` modules: `actuator.mock` and `feedback.mock` with plant parameters (deadband, saturation, optional one-tick delay, seeded encoder noise), `imu.mock` on the shared IMU state and calibration codec, `fusion.mock`, the real `controller.cascade_pid`, and `actuator.servo_pwm` over a simulated 8-channel / 4-timer LEDC backend. vdev does not register `actuator.pwm_dir` or `feedback.quadrature`.
- The real `bus.i2c` and `imu.i2c` (see [Simulated I2C sensors](#simulated-i2c-sensors)).
- Aux controllers (see [Aux controllers](#aux-controllers)): `bus.sim`, `link.aux` and the aux raw-I/O types `actuator.aux_pwm_dir`, `feedback.aux_quadrature` and `actuator.aux_servo_pwm`.
- The link settings, the trial, its timeout and LINK_CONFIRM, stored in the state directory like on a device.
- Core v14, time v1 and diagnostics v4. CPU load reports 255 (unavailable). Diagnostics use fixed 254-slot identities and a bounded record queue; control loops never allocate them.
- Time requests use the shared codecs, take RX time at dispatch, and patch TX time and CRC when their queued write begins. Malformed time requests are dropped and counted. See the [time contract](../../docs/protocol/time.md).
- Native real-time guard violations in loop, controller and mock ticks are counted and reported on stderr. Safe mode starts no loop threads.

## Aux controllers

vdev registers `bus.sim`, the simulated aux bus ([mod_bus](../../firmware/components/mod_bus/README.md)): each `link.aux` node on it gets a simulated aux, the aux firmware's own common code on a built-in ESP32-S3-like board (GPIO 1..18). The node and the aux types (`actuator.aux_pwm_dir`, `feedback.aux_quadrature`, `actuator.aux_servo_pwm`; [mod_aux_link](../../firmware/components/mod_aux_link/README.md)) run as on a device. `bus.sim`'s `present_mask` makes an aux vanish and come back freshly booted, and `loss_permille` drops exchanges. Both sides report vdev's own firmware version, so the link comes up.

The simulated peers exchange aux link v4 and use a matching simulated
board ID and hash. Set a `unit` for each motor, encoder and servo, and
an `ledc_timer` for each servo. A combined controller takes both
`motor_unit` and `encoder_unit`.

A plant thread (`src/aux_plant.cpp`, 1 kHz) moves the encoders: on each simulated aux the k-th encoder channel follows the k-th motor channel, in channel order (the order the aux instances started, which is layout order; a channel the aux opened and then closed keeps its place), as a first-order motor of 2880 counts/s at full duty (2 rev/s at 1440 counts/rev) and a 0.1 s time constant. A count the plant did not write (a freshly booted aux) restarts it from that count, at rest. Servo pulses have no plant. The host suite's `host-aux` (`host/test/aux_smoke.py`) drives it end to end.

`controller.aux_cascade_pid` uses a combined motor and encoder channel.
Its encoder follows that channel's own motor and the aux's simulated
control deadlines run between bus exchanges. This lets the same plant
exercise the controller over a slower I2C connection.

vdev links the shared motor logic for the aux types, so it also has `actuator.pwm_dir`'s and `feedback.quadrature`'s factories, which fail (`src/motor_hw_sim.cpp`); vdev does not register those two types.

## Simulated I2C sensors

vdev registers the real `bus.i2c` ([mod_bus](../../firmware/components/mod_bus/README.md)) and `imu.i2c` ([mod_imu_i2c](../../firmware/components/mod_imu_i2c/README.md)) over its own I2C master (`src/i2c_master_sim.cpp`, imu_i2c/D-39). Every `bus.i2c` unit it opens (units 0 to 7) hosts four sensors from [i2c_sim](../../firmware/components/i2c_sim/README.md), each with its own registers (imu_i2c/D-40):

- a BNO055 at 0x28 and at 0x29;
- an MPU6050 at 0x68 and at 0x69;
- any other address NACKs.

All of them follow one motion: a constant yaw of 0.1 rad/s about +z (as `imu.mock` turned) with gravity on +z and no noise; `imu-motion` changes the rate. The BNO055's calibration levels read 0 until its offsets are written, as `calibration_apply` or a saved calibration at start does, then 3 (imu_i2c/D-41). The sensors power on when vdev starts and keep their state across REBOOT, as sensors do when the MCU resets; a new process powers them on again. A missing sensor is made with `i2c-unplug`.

The pins `bus.i2c` opens are checked against vdev's board (`--board`), like the core's own pin checks. A NACK reaches `bus.i2c` as a transfer abort and a timeout as a timeout, with the ESP32-S3 backend's error codes; a simulated timeout returns at once. `bus_master::sleepMs` sleeps for real, and the sensors run on a monotonic process clock (the core's boot clock restarts at REBOOT). So the BNO055 driver's 400 ms start wait and its mode switches (19 ms into CONFIG, 7 ms out) take real time: each BNO055 instance adds about half a second to a boot.

## Transport

One client owns the device at a time; extra TCP connections are closed. A PTY keeps its slave open across CLI invocations and reboots.

A PTY carries bytes whatever its rate is, and has no pins. vdev therefore drops every byte in both directions while the client's termios rate is not the running `link.baud`, or the running pins are not the ones the simulated wires are on (43/44 at start; the scenario `wires` moves them). Over TCP the link settings work and change nothing about the traffic.

Command, diag and time replies have a two-second drain deadline from enqueue. A failed TCP drain closes the connection and cancels a pending reboot. A failed PTY drain drops queued replies and effects but keeps the master, so a new client can reconnect. Idle PTY streams may wait for a reader; their queues stay bounded and newer status samples replace pending ones. Slow streams use latest-wins queueing; stream coalescing compares the channel, so one group never replaces another group or the status stream.

REBOOT writes its reply before the core is rebuilt; loops, boot clock and diagnostics then reset. Over TCP, vdev then disconnects gracefully: it sends FIN, discards further input (frames pipelined behind REBOOT are lost, as on a device) and closes when the client closes or after one second. A new client can connect during that second. A plain close with unread input would send RST, which on Windows discards the client's unread reply.

## Scenario controls

These are native test controls, not wire operations; without the options below vdev behaves normally.

`--safe-mode` seeds the crash counter before boot so the real core enters safe mode. `--scenario-file PATH` polls a local control file. Replace its content with one line, `<sequence> <action>`, using an increasing unsigned sequence; an already consumed sequence is ignored. For example, write `1 fault`, then replace it with `2 fault-clear`. Each accepted line prints `SCENARIO`.

| Action | Effect |
|---|---|
| `fault`, `fault-clear` | Raise/clear the real `core.LoopStalled` condition for loop 0; acknowledgement still uses the real core service |
| `stall`, `resume` | Stop/resume transport RX/TX while the core keeps running |
| `slow N` | Delay ordinary core/diag request dispatch by 0..1000 ms; fast DISARM and time/status keep running; at most four delayed requests per peer |
| `reboot` | Rebuild the core, closing TCP or retaining the PTY and emitting Boot |
| `drop-config-reply N` | Suppress the Nth following CMD_CONFIG reply after the real mutation, once (0 disables, maximum 32) |
| `drop-set-reply N` | Suppress the Nth following PARAM SET reply after the real mutation, once (0 disables, maximum 32) |
| `drop-disarm N` | Ignore the next N fast DISARM requests, including their replies (maximum 32) |
| `drop-arm-reply N` | Suppress the Nth following ARM reply after applying the real operation, once (maximum 32) |
| `drop-reboot N` | Ignore the next N SYSTEM REBOOT requests: neither applied nor answered (maximum 32) |
| `drop-action-reply N` | Suppress the Nth following ACTION RUN reply after the action ran, once (maximum 32) |
| `drop-confirm N` | Ignore the next N LINK_CONFIRM requests: neither applied nor answered (maximum 32) |
| `drop-confirm-reply N` | Suppress the Nth following LINK_CONFIRM reply after applying it, once (maximum 32) |
| `wires TX RX` | Move the simulated wires of a PTY to these GPIOs |
| `loop-stall LOOP MS` | Stall one tick of a running loop for 1..10000 ms (the bench stall, without its wire gate), so its sources age |
| `stats` | Write `PATH.stats`: received prefix/value command-frame counts, fast DISARM, REBOOT, ACTION RUN, LINK_CONFIRM and PARAM SET request counts, configured command group IDs/loops/widths |
| `imu-motion RATE` | Set the yaw rate of every simulated IMU to RATE rad/s (0 at rest, at most ±20); the yaw stays continuous |
| `i2c-fail UNIT ADDR nack\|timeout N` | Fail the next N (0 to 1000) transfers to ADDR on I2C unit UNIT with a NACK or a timeout; ADDR in decimal or `0x` hex |
| `i2c-unplug UNIT ADDR`, `i2c-replug UNIT ADDR` | Unplug the sensor at ADDR (every transfer NACKs), or plug it back in: it powers on again, as a fresh sensor |
| `imu-reset UNIT ADDR` | A spontaneous reset of the sensor at ADDR: an MPU6050 goes back to sleep, a BNO055 back to CONFIG with calibration levels 0 (it answers again 650 ms later) |
| `i2c-hold UNIT on\|off` | Hold SDA low on unit UNIT: every transfer times out and the master reads SDA low; `bus.i2c`'s line clearing (nine clocks) frees it, as `off` does |
| `aux-outputs NODE` | Write the PWM magnitude and driver enable of each of the first two open simulated aux channels to `PATH.stats`, one channel per line |

The `stats` counters let GUI tests prove they sent no input value frames and did not adopt another owner's groups. The GUI scenario runner `host/gui/tests/scenarios.py` creates isolated temporary state and control files and never sends these injections to a supplied physical endpoint; see [GUI screenshots and backend checks](../gui/README.md).

## Persistence and crashes

Only one process can own a state directory; an OS-level lock is released on exit. `kv/<namespace>.<key>.blob` holds each KV blob, written through the native [file store](../../firmware/components/core_os/README.md) by flushed temporary file and atomic replace. Temporary files left by a kill are ignored. The core's A/B generation commit preserves the previous complete configuration if the process dies mid-save. This models process termination and host filesystem durability, not a physical storage device on power loss. With `DRIVELINK_VDEV_NO_SYNC=1` in its environment, vdev keeps the atomic replace but skips the flushes for every file it writes: KV blobs, `boot.state` and the OTA metadata in `ota.bin`. State still survives a killed process, not an OS crash. Every host CTest test sets it ([`TestEnv.cmake`](../cmake/TestEnv.cmake)), however ctest is run, because a flush per blob made SAVE outlast the host's 1.5 s request deadline on Windows CI runners.

`boot.state` stores the crash counter and a running marker with version and checksum. A kill or abort without orderly shutdown, including Windows `TerminateProcess` in test cleanup, counts as a crash on the next start; three consecutive crash resets enter safe mode, and the 30-second clear timer updates the file too. SIGINT and SIGTERM shut down cleanly on Linux. REBOOT and EXIT_SAFE_MODE are not crashes. Do not delete or edit `boot.state` while vdev runs; malformed boot metadata fails startup.

Without a state directory attached, native unit tests keep the in-memory store with its deterministic failed and torn-write injection.

CTest also enables `DRIVELINK_VDEV_TEST_TRACE=1`. vdev then writes a stderr line
when a SAVE starts and ends, and when it disarms or enters Fault. Each line has
the device time, arm state, disarm reason, per-loop overrun counts and
`max_tick_gap_us`, the longest time since the previous line that the thread
serving requests did not run. A SAVE that a test gave up on is a start line
without an end line; one that waited before its dispatch shows a long gap. The
test fixtures include stderr in failure output.
Windows CTest sets `DRIVELINK_VDEV_TEST_PRIORITY=1` to move its normal-priority
vdev processes to above-normal priority. This gives the vdev loop and request
threads earlier CPU time under load while they use the core's usual deadlines.

## OTA simulation

The real core OTA service runs on a native two-slot backend. `ota.bin` in the state directory stores checked slot and build identities and boot state. A fresh baseline uses the compiled source build ID, zero-extended to the simulated full hash. A candidate's descriptor supplies its simulated identity and version, while GET_INFO keeps the `-vdev` suffix so hardware-only preflights still refuse.

FINISH only prepares; an explicit SYSTEM REBOOT commits after its reply is written. While that after-reply action is queued, later core commands get `Busy/StagingBusy`; fast DISARM and time stay available. A failed drain or cancelled queue cannot commit, and a failed select keeps the service gated for STATUS-based recovery. Pending boot, confirmation and next-reset rollback survive soft and process restarts; uploaded bytes and handles do not. Corrupt metadata fails closed. See the [OTA simulator notes](../../docs/protocol/ota.md#partition-table-and-simulator) and the [host OTA campaign](../README.md).

## Desktop timing

On Windows, vdev requests 1 ms timer resolution before starting the core and releases it after all core threads stop; startup fails if Windows refuses. This keeps coarse default waits from dominating short loop periods but does not make scheduling real-time. Period accounting, overruns and all control and safety rules are unchanged.

Native scheduling jitters more than a board. The safety monitor disarms when a loop misses three periods plus 5 ms, and a busy PC can pause vdev for over 100 ms. Tests that stay armed for seconds therefore run every loop at 10 Hz (a 305 ms limit); host integration runs testgen at 50 Hz, and deterministic native tests cover exact timing.

## Limits

vdev cannot make a UART fail to open on a link. It cannot establish ESP image execution, eFuse compatibility, flash timing or power-loss behavior, and a native BenchStall exercises the monitor but not the Task WDT panic reset. Those checks need the bare board; see the [bench instructions](../../docs/bench.md).
