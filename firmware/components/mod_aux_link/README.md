# Aux link node and aux types

DriveLink's side of an auxiliary controller ("aux") on a bus: the `link.aux`
node, which runs the aux link session and its exchanges, and the module types
that run on the aux's channels. The
[wire contract](../../../docs/protocol/aux-link.md) covers both sides,
[DriveLink's choices](../../../docs/protocol/aux-link.md#drivelinks-side)
included. Runtime settings come from the type YAML; there is no Kconfig.

| Type | Generated reference | Definition |
|---|---|---|
| `link.aux` | [link.aux.md](../../../docs/protocol/types/link.aux.md) | [YAML](../../../protocol/defs/link.aux.yaml) |
| `actuator.aux_pwm_dir` | [actuator.aux_pwm_dir.md](../../../docs/protocol/types/actuator.aux_pwm_dir.md) | [YAML](../../../protocol/defs/actuator.aux_pwm_dir.yaml) |
| `feedback.aux_quadrature` | [feedback.aux_quadrature.md](../../../docs/protocol/types/feedback.aux_quadrature.md) | [YAML](../../../protocol/defs/feedback.aux_quadrature.yaml) |
| `actuator.aux_servo_pwm` | [actuator.aux_servo_pwm.md](../../../docs/protocol/types/actuator.aux_servo_pwm.md) | [YAML](../../../protocol/defs/actuator.aux_servo_pwm.yaml) |
| `controller.aux_cascade_pid` | [controller.aux_cascade_pid.md](../../../docs/protocol/types/controller.aux_cascade_pid.md) | [YAML](../../../protocol/defs/controller.aux_cascade_pid.yaml) |

Both main controllers, vdev and the native tests register them. On the
device, wire the node to `bus.spi` or `bus.i2c` and put the aux types on the
same loop.

## Source map

| Files | Responsibility |
|---|---|
| [`engine.hpp`](include/mod_aux_link/engine.hpp), `src/engine.cpp` | `AuxLinkEngine`: the protocol, pure C++ over the [bus API](../mod_bus/README.md). It knows nothing of the core. |
| [`update_driver.hpp`](include/mod_aux_link/update_driver.hpp), `src/update_driver.cpp` | `UpdateDriver`: the steps of an [update](#updates), pure, run by the engine |
| [`rom_driver.hpp`](include/mod_aux_link/rom_driver.hpp), `src/rom_driver.cpp` | `RomDriver`: a [recovery](#recovery) through the STM32 ROM bootloader, pure, run by the engine |
| [`module.hpp`](include/mod_aux_link/module.hpp), `src/module.cpp` | The `link.aux` instance: binds the params and signals, calls the engine in its loop and turns the engine's state and events into diag codes |
| [`backends.hpp`](include/mod_aux_link/backends.hpp), `src/backends.cpp` | The [aux backends](#the-aux-types) of the shared motor and servo seams |
| [`types.hpp`](include/mod_aux_link/types.hpp), `src/aux_types.cpp` | The raw-I/O aux types |
| `src/aux_controller.cpp` | The [closed-loop controller](#closed-loop-controller) |
| [`reset_line.hpp`](include/mod_aux_link/reset_line.hpp) | The [NRST](#rules) seam: an open-drain GPIO on the [ESP32-S3](../../platforms/esp_idf/module_adapters_idf/src/reset_line_idf.cpp) and the [STM32H723](../../platforms/stm32/module_adapters/src/reset_line_stm32.cpp), a fake natively (`src/native/`) |

Nothing here is platform-specific: the node rides `bus.spi` or `bus.i2c` on
either main.

## The tick

`link.aux` is `realtime: any` and runs in its bus's loop (refs share a loop).
It opts in to the core's
[end-of-tick hook](../core/README.md#the-tick), so in each tick of that loop:

1. `tick()`: `poll` the reply of the exchange started last tick. A reply that
   did not finish, fails a check (length, version, kind, CRC, node id,
   payload) or does not echo the previous request's SEQ is a **lost cycle**:
   aux readings are not fresh this tick. An exchange the bus still has
   pending is a lost cycle (and `ReplyLate` once); it is polled again each
   tick, no new one starts until it ends, and its late reply is discarded.
2. The other instances of the loop tick (the aux types).
3. `endTick()`: `start` the next cyclic exchange with this tick's commands.
   A mailbox frame goes in the same transfer when the previous command
   announced it (one tick ahead).

Everything is bounded and allocation-free during a tick. The node reserves
its packed wire time with the bus and supplies decoded-frame status for I2C
recovery.

**Memory.** The engine owns the decoded HELLO, the CONFIGURE request and the
mailbox endpoint. The node's RAM allowance, counted when the layout starts,
includes the link engine with the hardware checker workspace, its reusable
cyclic reply decode storage, and the I2C driver's per-node allocations. The
core's update buffer is counted once for all nodes.

## The session

**Bringing the link up**

- **New session.** From start, and after every restart, commands carry the
  new-session flag on the empty image until a reply echoes one; then the
  mailbox starts. Mailbox frames in replies before that are ignored: the aux
  prepared them before it reset its mailbox.
- **HELLO, PIN_DRIVE, CONFIGURE, START** go over the mailbox, one request at a time.
  - A request stalled for `kRequestStallExchanges` (16) mailbox exchanges is
    sent again (counted in `RequestRetried`). After `kRequestAttempts` (3)
    stalled sends the session restarts.
  - After the last request fragment is acknowledged, live gains and
    integrator reset get an extra aux control period rounded up to loop
    ticks.
  - Every CONFIGURE uses a new epoch.
- **Board identity.** Before CONFIGURE, the node looks up the board ID from
  HELLO, checks its table hash and validates its channels as one node's
  layout. An unknown ID or hash mismatch raises `BoardMismatch`. Empty cyclic
  exchanges continue for diagnostics, with ARM blocked if channels are
  requested.
- **The START switch.** After START Ok: one more command in the old layout
  without "mailbox follows", then the switch transfer, the first in the new
  layout and cyclic-only. Its reply was prepared in the old layout, so it is
  ignored. The link is `cyclic` at the first good reply in the new epoch.
- **No channels.** A node that no aux instance uses skips CONFIGURE and
  START: it runs on the empty image, cyclic once a reply shows that the link
  works at its drive levels.

<a id="drive-levels"></a>**Drive levels**
([PIN_DRIVE](../../../docs/protocol/aux-link.md#pin_drive)). `miso.drive`,
`sda.drive` and `scl.drive` are the aux's link pins; the aux types hold their own
pins' settings and pass them on with `setPinDrive()`.

- The engine resolves them with the aux's board table and `Bus::actualClockHz()`,
  and sends one list per session.
- An aux that doesn't take the list, or a link pin that lacks its level, raises
  `DriveNotApplied`: those pins run at their default.
- A channel pin that lacks its level refuses its channel (`ConfigRejected`). The
  core can't check these when they are set: only HELLO names the board.
- A change starts a new session, one for all the changes of a tick. A change that
  reaches the loop while armed waits for the disarm (pin_drive/D-30).
- The new session drops the aux's configuration, so its servos get no pulses until
  the link is cyclic again, also one held by `hold_park`: a load it holds can move.

**An aux in its bootloader** (a HELLO that reports program 1) gets no
CONFIGURE, whatever the bootloader's version (aux_controller/D-28).

- The node sends PIN_DRIVE for the link pins once per session, asks
  UPDATE_STATUS for the hold reason, keeps the empty image (the
  link stays `down`), and asks HELLO again every `kBootloaderRetryUs` (1 s).
- A hold other than the reset window (where the bootloader starts the app by
  itself) raises `AuxInBootloader` (latched, blocks ARM) with a
  `BootloaderHold` record of the reason (aux_controller/D-32). The app's
  HELLO clears it.

**Restarts and holds**

- **Restart the session:** a new aux session id (an aux reboot, the
  `AuxReset` record; during a hold the hold runs out first), and, while
  running, an empty or unconfigured reply after a good one in the new epoch
  or no good reply for the effective timeout.
- **Hold the link down** for `kRetryHoldUs` (1 s) on the empty image (an aux
  that ran a configuration drops it), then restart:
  - a REJECTED or UNSUPPORTED answer (except the [PIN_DRIVE](#drive-levels) ones
    that leave the defaults), a refused channel or START;
  - a HELLO, PIN_DRIVE, CONFIGURE or START response that does not decode, or carries
    another epoch or channel count;
  - another link version or firmware VERSION;
  - a CONFIGURE, START or switch that finds the node armed.

<a id="updates"></a>**Updates.** The core hands the node an
[aux update](../../../docs/protocol/aux-update.md) while disarmed; its loop takes
it at the next tick and the state is `updating` until it ends.

- `UpdateDriver` replaces the session: it reaches the bootloader, checks the
  aux's MCU and board, streams the image, and has it verified and started. Each
  tick still runs at most one exchange, and one request is open at a time.
- PIN_DRIVE for the link pins follows each bootloader HELLO; a link that goes
  silent after it five times ends the update.
- **Silence** for 1 s restarts the mailbox session; with `nrst` wired it pulses
  the line for 10 ms, up to three times (state `held_in_reset`), then ends
  Unreachable. An aux that restarts after it took image bytes ends LinkLost;
  before that the update starts over.
- **BOOT_APP** is sent up to three times: an aux that didn't see its answer arrive
  never restarted.
- **An abort** before UPDATE_BEGIN, or an UPDATE_BEGIN refused for the image's size,
  starts the app again. Once the bootloader has
  begun, it is left there.
- The new app's HELLO ends the update; the session then starts as after any
  restart. An update's own resets raise no `AuxReset`.

<a id="recovery"></a>**Recovery.** A job of the kind Recovery writes the aux's
[bootloader](../../../docs/protocol/aux-update.md#recovery) through its ROM
bootloader. `RomDriver` takes the link's place, one
[ROM transfer](../mod_bus/README.md#rom-access) a tick.

- It claims the bus, waits until the other nodes hold their auxes in reset
  (state `held_in_reset`), pulses NRST with BOOT0 high and waits 150 ms for the
  ROM. Only the F411 (product ID 0x431) is known (`romChip()`).
- **The read-back is the proof,** not the ROM's ACK: an older ROM repeats its
  last ACK over SPI while it still works, and none reports a protected sector.
  Each erased sector is read back blank, and each block read back as written.
- **A lost or refused frame,** or a wrong read-back, enters the ROM again and
  repeats that step; three times without progress end the job.
- The first block, with the reset vectors, goes in last, once the SHA-256 of what
  was read back matches: a recovery interrupted before that leaves nothing that
  starts. One cut off during this last write may leave a bootloader that faults
  at once, and a new recovery replaces it.
- The other auxes' resets raise no `AuxReset` and don't count in `reset_count`.
- However it ends, BOOT0 is low, the aux restarted and the bus free. After a
  success any program's HELLO, from the right board, ends the job.

**Armed implies cyclic.** Armed while the link is not cyclic (an ARM can race
a session restart: the core checks `LinkDown` before the node raises it)
reports `LinkLost` at every poll, so the device disarms. CONFIGURE, START and
the switch happen only while disarmed: a HELLO answered while armed waits for
the disarm before CONFIGURE.

**Cyclic data**

- **Readings.** Encoder counts from the latest good running reply, with the
  sample time on DriveLink's clock: the start of the exchange whose request
  the aux answered, plus `sample_offset_us`. Fault bits per channel.
- **Commands.** Per-channel atomic slots (duty, servo output and fallback,
  force bits), written from any context; every motor starts forced. The arm
  generation steps at every arm.
- **Closed loop.** The owning loop supplies the mode, setpoint and command
  counter through `setClosedLoopCommand()`.
  - The engine sends the existing force bit when disarmed or forced.
  - An arm or mode change sends a counter baseline until the expected cyclic
    reply echoes it. An arm boundary stays forced during this exchange. The
    engine then sends the latest input, so the first fresh receipt survives
    loss or delay of the boundary frame.
  - `reading(channel).closed_loop` holds the latest basic or full telemetry.
    Its timestamp uses the exchange start because closed-loop telemetry
    carries no per-sample offset.
- **Gains and actions.** `setClosedLoopParams()` queues a complete snapshot.
  - The engine stages all initial snapshots between CONFIGURE and START,
    including after an aux reboot.
  - `closedLoopParamsPending()` remains set until the latest snapshot is
    acknowledged. The engine retries with the same token.
  - `requestResetIntegrators()` queues one action per cyclic channel. A
    session loss cancels pending actions and restages gains.

## The channel API

An aux instance gets the node through its `node` ref and
`queryInterface(kNodeInterface)` ([`module.hpp`](include/mod_aux_link/module.hpp)).

| Call | Context |
|---|---|
| `engine().addChannel(config, owner)` | The instance's `start()`, before the loops run |
| `setDuty`, `setServoOutput`, `setServoFallback` (or `setServo` for both), `setForced` | Any |
| `reading(channel)`, `channelResult(channel)` | The loop |
| `channelFault(channel)` | Any |
| `lifetime()` | Keep it to know when the node is gone |

## The aux types

`actuator.aux_pwm_dir`, `feedback.aux_quadrature` and `actuator.aux_servo_pwm`
are the shared logic of `actuator.pwm_dir`, `feedback.quadrature` and
`actuator.servo_pwm` ([mod_motor](../mod_motor/README.md#shared-logic),
[mod_servo](../mod_servo/README.md#shared-logic)) with their own traits and an
aux backend on one channel of the node their `node` ref names.

- **Items.** They have their twins' items with the same ids and names (so
  `controller.cascade_pid`, ROS joints and the Tune page find them alike),
  plus `node`; the `drive` settings have ids of their own. Their pin params are plain u8 in the aux board's numbering,
  with 255 for unset. The node checks them and their explicit units against
  the board reported by HELLO.
- **Loops.** The motor and encoder are `realtime: required`, so their node's
  bus must be real-time; the servo runs on any.
- **Start.** Each type binds its own pins and `node` ref. The shared setup
  resolves the node and registers the channel's CONFIGURE record before
  opening the backend. `InitFailed` stages: 1 a pin unset, 2 the node unwired
  or not a `link.aux`, 3 the node refused the channel (16 already). Channels
  are numbered in start order, which is layout order. A missing, silent or
  refusing aux never fails start.
- **Motor.** `write` stores the duty (`round(duty × 32767)`, ±32767) in the
  slot; `forceLow` and `releaseForce` set and clear the force bit. Every
  motor starts forced. The cap, invert, the reversal's zero tick and the
  force gate stay in the shared logic on DriveLink.
- **Encoder.** `SampleTiming::Measured`: the count from the latest good reply
  with its sample time on DriveLink's clock, not fresh on a lost cycle. After
  an aux reset or a new configuration (the node's reset count or epoch
  changed) the first sample continues the last count (an offset the backend
  keeps) and is a `restart`, so the estimator re-primes on it: the sample is
  its new base and the velocity starts again from 0. Motion during the gap is
  lost.
- **Servo.** The output and the
  [watchdog fallback](../mod_servo/README.md#fallback-pulse) are the shared
  logic's 14-bit duty ticks converted to µs at `pwm_freq_hz`, each set apart
  (`setServoOutput`, `setServoFallback`: one CAS on the slot), so the monitor
  stopping the output and the loop moving the fallback never undo each other.
- **Faults.** A channel's fault bit in the reply is a write or read error
  (`channelFault`, atomic, safe from the monitor), so the shared logic raises
  its own `DriverFault` or `ReadFailed`. The bits clear when the session
  restarts or holds: while the link is down only `LinkDown` stands.
- **`ConfigRejected`** (latched, `blocks_arm`): raised in the backend's
  `poll()` (the loop, each tick) while the node's last CONFIGURE refused the
  channel; cleared once one accepts it, or when the instance goes. The node's
  `ConfigRejectReason` record and `last_refusal` give the reason, and its
  `LinkDown` stays raised.
- **Lifetime.** The core destroys instances in layout order, so the node goes
  before the aux instances that use it, and the servo logic stops its output
  from its destructor. Each backend holds the node's lifetime flag
  (`Node::lifetime()`) and touches the engine only while it is set.

## Closed-loop controller

[`controller.aux_cascade_pid`](../../../docs/protocol/types/controller.aux_cascade_pid.md)
owns one combined PWM/DIR and quadrature channel on its `link.aux` node.

- **Setup.** Configure the aux pin numbers, then save and reboot to create
  the channel. The node and controller share a loop on either SPI or I2C.
- **Rates.** `control_hz` sets the aux control timer; the DriveLink loop sets
  the bus rate. `telemetry` selects basic state or full PID terms, including
  integrators. Changing the control rate or telemetry while disarmed
  renegotiates the node's CONFIGURE and restages gains for all its
  closed-loop channels.
- **Commands.** The active input's receipt advances the command counter once
  per receipt after the latest ARM or mode boundary.
- **Safety.** The core emergency-stop list sets the channel's force bit from
  the monitor. The same aux watchdog and output reversal rules apply as for a
  raw motor channel.
- **State.** The controller publishes the last state, `state_age_us` (maximum
  with no state from the current configuration), and `params_pending`. With
  basic telemetry the PID term signals read zero once new state arrives.
- **Gains.** PARAM SET answers when DriveLink applies the local value. The
  loop-context `params_ready` action returns true when the link is cyclic and
  the latest gain snapshot has been acknowledged.
- **`reset_integrators`** queues one reset and returns Busy if the link is
  down or another reset is pending.

## Timeout

The aux watchdog timeout is `timeout_ms`, or with 0 (the default) the floor:
3 loop periods + 5 ms + the bus's estimate of one cyclic and one mailbox
exchange of this node's layout, rounded up to a millisecond, at most 1000 ms.
The `effective_timeout_ms` signal shows it.

- An explicit value below the floor, or a floor above 1000 ms, raises
  `TimeoutTooShort`.
- A new effective value (a loop rate or `timeout_ms` change, both locked while
  armed) reaches the aux by a new CONFIGURE, sent once disarmed.
- The same timeout is DriveLink's: no good reply for that long drops a
  running link.

## Diagnostics

Arguments are in [diag codes](../../../docs/protocol/diag-codes.md).

| Code | When |
|---|---|
| `InitFailed` (record) | At start: stage 1 the bus ref unwired or not a bus, 2 the bus refused the node id, 3 the NRST pin or its drive. A missing or silent aux never fails start. |
| `LinkDown` (latched, `blocks_arm`) | The link is not cyclic. Raised at start. |
| `LinkLost` (latched, `disarms`) | Only while armed; see below. |
| `VersionMismatch` (latched, `blocks_arm`) | HELLO had another link version or firmware VERSION (`core_os::firmwareVersion()`); clears when one matches. |
| `BoardMismatch` | [Board identity](#the-session). |
| `AuxInBootloader` (latched, `blocks_arm`), `BootloaderHold` (record) | [An aux in its bootloader](#the-session). |
| `DriveNotApplied` (latched, a warning) | [Drive levels](#drive-levels). |
| `TimeoutTooShort` (latched, `blocks_arm`) | [Timeout](#timeout). |
| `AuxReset` (record) | An aux reboot: the old and new session ids. |
| `ConfigRejectReason` (record) | A refusal: the channel's owner and `kind << 8 \| reason`, also the `last_refusal` signal. |
| Counters | `ReplyLate`, `ReplyCrcError`, `ReplyHeaderError`, `ReplyNodeIdError`, `ReplySeqError`, `BusError`, `RequestRetried`. |

- **`LinkLost`** is raised by: the link not cyclic, the timeout, an aux reset,
  a dropped configuration, a reply in another epoch, or the watchdog flag in a
  reply to a command with the current arm generation (a stalled DriveLink
  loop; a cut request direction fails the SEQ rule and ends in the timeout).
  It is cleared at the disarm (`onArmTransition(false)`), so ACK_FAULT can
  clear the Fault while `LinkDown` keeps ARM blocked.
- **Records** come from the loop, which may be real-time: only on session
  transitions, each code capped at one per second; the rest count in
  `RecordsDropped`.

Signals: the link state, good and lost cycles, the reply age, the effective
timeout, the aux's link version, firmware VERSION, build id, MCU, transport
and program from HELLO, its reset count and the last refusal.

## Rules

- **Paused actions.** The node calls `InstanceContext::refusePauseWhileArmed()`
  at start: while armed, the core refuses paused actions on its loop, since a
  pause stops the frames and every aux on the loop would trip
  ([core README](../core/README.md#parameter-staging-and-paused-actions)).
  Disarmed, a pause runs and the node keeps its session: the reply waiting
  from before the pause is accepted, and the aux's tripped watchdog clears at
  the next arm (a new arm generation).
- **NRST** is driven open-drain, at the level of `nrst.drive`, and held released (high-Z); the node never
  holds an aux in reset. `ResetLine` is not copyable
  (`core_os::NonCopyable`). Each open sets up its pin before it makes the
  object, so it doesn't use `core_os::openOrNull()`. The WeAct bench wires
  PD10 to the S3 aux's EN (multi_controller/D-166).
- **Destruction** never touches the bus (see the
  [bus API](../mod_bus/README.md#the-bus-api)). The node clears its latched
  codes.

## Tests

- The engine against the aux's own common code: `test_aux_link_engine.cpp`,
  and the DriveLink half of the conformance suite,
  `test_aux_conformance.cpp`.
- The update driver against the aux's `LinkSlave` and the bootloader's `Updater`:
  `test_aux_update_driver.cpp`; through the core on `bus.sim`:
  `test_core_aux_update.cpp`.
- The backends against the engine and aux_common over `FakeBus`:
  `test_aux_types.cpp`.
- The types end to end in a Core on `bus.sim`: `test_aux_types_module.cpp`.
- The closed-loop controller on both simulated buses: descriptor parity, the
  force bit before loop disarm, live reconfiguration and fresh receipts.
- vdev runs the types with a plant
  ([vdev README](../../../host/vdev/README.md#aux-controllers)).
