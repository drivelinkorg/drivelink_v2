# Aux firmware common

The target-independent part of the aux controller firmware: pure C++20, namespace
`drivelink::aux_common`, CMake target `drivelink_aux_common` (on
`drivelink_protocol`, `hwcaps`, `cascade` and `velocity_estimator`). Every aux
target builds it.

## Source map

| Header | Holds |
|---|---|
| [`time.hpp`](include/drivelink/aux_common/time.hpp) | `TimeUs` and its wrap-safe spans |
| [`board.hpp`](include/drivelink/aux_common/board.hpp) | `Board`, `checkBoard()` |
| [`configure_check.hpp`](include/drivelink/aux_common/configure_check.hpp), [`channel_claims.hpp`](include/drivelink/aux_common/channel_claims.hpp) | The CONFIGURE check |
| [`hal.hpp`](include/drivelink/aux_common/hal.hpp) | The interface a target implements |
| [`watchdog.hpp`](include/drivelink/aux_common/watchdog.hpp) | The command watchdog |
| [`channel_bank.hpp`](include/drivelink/aux_common/channel_bank.hpp), [`closed_loop.hpp`](include/drivelink/aux_common/closed_loop.hpp) | The channels and their safety rules |
| [`transfer.hpp`](include/drivelink/aux_common/transfer.hpp) | SPI and I2C transfer geometry |
| [`link_slave.hpp`](include/drivelink/aux_common/link_slave.hpp) | The link state machine |
| [`program_handler.hpp`](include/drivelink/aux_common/program_handler.hpp) | The bootloader and update hook |

## Rules

- **Purity:** no IDF, HAL, RTOS or OS headers, no clocks, logging, exceptions,
  RTTI or allocation.
- **Time** comes in as a `TimeUs`, a free-running u32 µs counter. Spans compare
  across its wrap, and a `now` slightly older than the time it is compared with
  reads as "not yet" (a span of 2^31 µs or more is negative).
- **Every call is bounded.** The target must allow timer calls to read feedback
  and write outputs.
- **Calls that can open or close channels** through `Hal` run where the target's
  `Hal` open and close are allowed (a task on ESP-IDF): `ChannelBank::start`/
  `stop`, and `LinkSlave::init`, `onTransfer`, `onCyclic` and `onMailbox`, which
  apply START and drop configurations.
- **One context** calls an object at a time; the target serializes (a spinlock,
  or one task).
- **Link codecs and constants** come from `drivelink::protocol::aux_link`
  ([docs/protocol/aux-link.md](../../docs/protocol/aux-link.md)).

## Board ([board.hpp](include/drivelink/aux_common/board.hpp))

A target's board file fills a `Board`:

| Field | Meaning |
|---|---|
| `transport` | SPI or I2C |
| `node_id_base`, `strap_pins` | the node id is the base plus the straps read high (strap *i* adds 1 << *i*), up to 3 straps; on I2C every combination must stay in 0x08–0x77 |
| `transport_pins`, `driver_enable_pin` | reserved, refused by CONFIGURE |
| `hardware` | generated `hwcaps::Board` identifying the allowed pins and units, and the link pins by function (`link_pins`). HELLO reports its ID and CRC-32. |
| `max_channels`, `limits` | what CONFIGURE may ask for |

`checkBoard()` checks that the hardware table agrees with the selected transport
and reserves its pins, straps and driver-enable output. The target refuses to
start the link if any check fails.

## CONFIGURE check ([configure_check.hpp](include/drivelink/aux_common/configure_check.hpp))

- `configureNodeValid()` checks the timeout (1–1000 ms).
- `checkConfigure()` checks the channel limit, electrical limits and all explicit
  pin and unit claims using `hwcaps::LayoutChecker`. The checker workspace stays
  in `LinkSlave`. Each accepted record supplies its resolved pins to the HAL.
- `checkFrameLimits()` marks records past the advertised cyclic frame limits as
  `TooManyChannels`.
- A refused record takes no resources, and a request with any refused record
  cannot be applied by START.

What a record claims:

| Record | Claims |
|---|---|
| Motor | PWM and DIR on distinct pins |
| Encoder | A and B, sharing its explicit counter unit |
| S3 servo | Its LEDC channel and timer |
| Closed loop | PWM, DIR, A and B together |

Channels sharing a timer must use the same frequency.

## HAL ([hal.hpp](include/drivelink/aux_common/hal.hpp))

The virtual interface a target implements: open, write and close per channel
class, encoder reads, the driver enable and the straps.

- Opens leave the output off and may fail (the channel gets its fault bit);
  closes leave the pins as at reset.
- `setPinDrive` sets a link pin's level. A channel's levels come with its open
  (`ResolvedChannel::drives`), which sets them before the output can be released.
- `motorWrite` writes DIR only with a nonzero magnitude.
- At boot the enable is off.
- Writes, reads, the enable and the straps never block or allocate. Opens and
  closes run only at START and when a configuration is dropped, where the target
  allows them (a task on ESP-IDF), and may allocate (the S3 target's opens create
  IDF driver handles).

## Watchdog ([watchdog.hpp](include/drivelink/aux_common/watchdog.hpp))

No valid command for the configured timeout trips it, once per loss.

- **Latch:** the trip latches (STATUS bit 0). It releases only when
  - a command carries an arm generation strictly newer than the one at the trip
    (`armGenNewer`), or
  - the aux drops its configuration (`disable()`, for the empty-image transition:
    DriveLink rebooted and its generation restarted). That also forgets the last
    generation seen.

  A new START keeps the latch.
- **Feeding:** every valid command feeds it: one for the configured layout and
  epoch (or, while a START switch is pending, the old layout and epoch), or the
  empty image. A command for another epoch does not (it drives nothing either).

## Channel bank ([channel_bank.hpp](include/drivelink/aux_common/channel_bank.hpp))

| Call | Does |
|---|---|
| `start(plan)` | Opens the plan's channels (closing the old ones) |
| `stop()` | Drops the configuration |
| `feed()`, `apply()` | Take a valid command |
| `poll()` | Runs the watchdog and finishes reversals |
| `serviceControl()` | Steps the due closed-loop channels |
| `readState()` | Fills encoder counts and the latest closed-loop telemetry |
| `anyMotorReleased()` | The session refuses CONFIGURE and START while it holds |

Safety rules (ask before changing one):

- **Off until commanded.** After START a motor needs a clear force bit (and after
  a trip a newer generation), a servo a nonzero output pulse.
- **Force bits.** A motor runs only while its force bit is clear, the latch clear
  and its hardware open; otherwise PWM low.
- **Trip.** Motors PWM low, then the driver enable off, then servos to their
  fallback pulse (0 stops them). Servos follow commands again as soon as frames
  return; motors only after the latch releases.
- **Reversal rule.** On a sign change: zero, at least one PWM period, then DIR and
  the duty of the latest command.
  - A return to the old sign during the wait applies at once (no DIR change).
  - After `start()` DIR counts as unknown, so the first nonzero output also waits
    one period from START.
  - `poll()` completes a due reversal between commands, so call it at least once
    per PWM period of the slowest motor.
  - `poll()` also marks each zero output settled once its period has passed, so a
    motor idle at zero for longer than the clock's 2^31 µs half range (~36 min)
    still drives at once, rather than waiting for the span to wrap.
- **Driver enable.** On only while configured, the latch clear and at least one
  motor released; switched on before a motor's PWM rises and off after every PWM
  is low.
- **Faults.** A channel that fails to open keeps its fault bit and stays off until
  the next START; it never toggles. A faulted encoder reads 0.

### Closed-loop channels

- **Open:** START opens the motor and encoder at the same channel index. If the
  encoder open fails, the bank closes the motor and latches the channel's fault
  bit until the next START.
- **Encoder fault:** `Hal::encoderSample()` can report a runtime read failure. The
  bank stops the motor and sets its fault bit until a successful sample. Output
  still needs a new command counter after recovery.
- **Hold and release:** after force, disarm, a new arm generation, an encoder fault
  or a watchdog trip, the cascade resets and holds PWM low until the channel can
  be released and a fresh command arrives. The first frame with a new arm
  generation or mode records the counter baseline.
- **Mode change:** while released, it runs the shared cascade's bumpless holding
  step.
- **Output:** the bank applies motor inversion and its duty cap before sending the
  result through the shared reversal path. Duty telemetry is the cascade output
  before the motor cap, inversion and reversal, as for the local controller.
- **Schedule:** call `serviceControl(now)` after checking the watchdog. It steps
  each due channel once with the measured interval, counts missed deadlines, and
  gives the target the next wake time through `nextControlDeadline(now)`. Late
  wakes sample once and advance to the next period on the original schedule. Raw
  encoder channels still sample as part of preparing a reply.

## Shared target helpers

Pure helpers every target uses around the link:

- [identity.hpp](include/drivelink/aux_common/identity.hpp): `parseVersion()`
  reads "MAJOR.MINOR.PATCH" with an optional `+`/`-` suffix for HELLO.
  `nextSessionId()` picks the boot's session id, never 0 and never the last
  boot's.
- [control_timer.hpp](include/drivelink/aux_common/control_timer.hpp):
  `ControlTimer` keeps a one-shot wake on the earliest closed-loop deadline
  and reports a failed timer call, so the periodic poll retries.
- [exchange_start.hpp](include/drivelink/aux_common/exchange_start.hpp): the
  exchange start from driver timestamps: the latest NSS edge at or before an
  SPI transfer's end, and the I2C start from the first request byte checked
  against the read-address match (±25 % of the request's bit time), with
  the fallback from the match.
- [hal_math.hpp](include/drivelink/aux_common/hal_math.hpp): a servo pulse
  in duty ticks at the backend's resolution (`servoDutyTicks()`), and a
  motor magnitude and DIR level as the motor seam's signed duty
  (`motorDuty()`).

## Transfer framing ([transfer.hpp](include/drivelink/aux_common/transfer.hpp))

The byte geometry and packing for SPI and I2C transfers
([Exchanges](../../docs/protocol/aux-link.md#exchanges)) are shared with DriveLink
in `protocol/`
([aux_link/transfer.hpp](../../protocol/include/drivelink/protocol/aux_link/transfer.hpp),
tested in `protocol/test/`); this header brings them into `aux_common`.

- **SPI:** cyclic frame zero-padded to `L = roundUp4(max(cmd, state))`; an
  announced mailbox frame follows at offset `L` (`L + 32` bytes total, at most
  276).
- **I2C:** cyclic frame concatenated directly with any announced mailbox frame
  (`cmd + 32` down, `state + 32` up).
- **`PreparedReply`:** the framed TX bytes (`tx`), whether a mailbox reply is
  packed (`packed`), and the minimum RX capacity (`rx_capacity`) the transport
  driver should accept, so SPI DMA truncates neither an unexpected packed transfer
  nor a growing layout switch at START.
- LinkSlave keeps the storage behind `tx` zero up to `rx_capacity`, so an SPI
  driver may clock it for `rx_capacity` bytes. Past `tx` an I2C driver sends
  filler (zero or 0xFF), never stretching SCL.

## Link slave ([link_slave.hpp](include/drivelink/aux_common/link_slave.hpp))

Passive pull-model state machine driven by a target transport driver and a
periodic timer.

### Calls

- `init(now)`: runs `checkBoard()`, checks the identity's frame limits
  (`max_command_bytes` 13..157, `max_state_bytes` 13..241, else
  `BoardError::FrameLimits`), reads the address straps once via `Hal` to compute
  `nodeId()`, resets state (every counter, wire and local, restarts) and prepares
  the initial empty cyclic reply. It refuses to start (`ready() == false`) on an
  error.
- `onTransfer(rx, exchange_start, have_start, now)`: handles one completed SPI or
  I2C transfer (cyclic request plus packed mailbox request when announced one tick
  ahead). It drives `ChannelBank` (`poll`, `feed`, `apply`) and `MailboxEndpoint`,
  samples encoders with `sample_offset_us` relative to the previous cyclic
  exchange's start, and rebuilds the next `PreparedReply`.
- `onCyclic(...)` / `onMailbox(...)`, `cyclicReply()` / `mailboxReply()`:
  separate-frame entry points for transports that do not pack mailbox frames into
  the cyclic transfer.
- `poll(now)`: checks the watchdog and due reversals, then serves due closed-loop
  control ticks. A watchdog change, a feedback fault change or a completed control
  request refreshes the prepared cyclic reply while keeping the packed mailbox
  fragment already prepared. It returns `true` so an idle transport driver can
  reload.

### Session

- **Requests:** serves `HELLO`, `CONFIGURE` (through `configureNodeValid()`,
  `checkConfigure()` and `checkFrameLimits()` against the identity's frame
  limits), `START`, `COUNTERS`, `REJECTED` and `UNSUPPORTED`.
- **PIN_DRIVE** ([wire](../../docs/protocol/aux-link.md#pin_drive)) is served here,
  also in a bootloader, and never reaches the program handler. The list is checked
  whole. Link pins change once the master acked the answer, by the hook
  ENTER_BOOTLOADER uses; START gives each channel its levels. Every `kNewSession`
  command puts the link pins at their defaults and drops the list.
- **CONFIGURE** is `REJECTED` as
  - `Malformed` when its body or timeout is bad;
  - `WrongState` while `anyMotorReleased()`, or for an epoch that is running or
    started (frames carry no length: only the epoch tells the layouts apart).

  Any CONFIGURE that is not accepted drops a plan held from an earlier one.
- **START** (`Ok`) opens the channels immediately (outputs off) while replies keep
  the previous wire layout (`L_old`), so `StartResponse` rides at `L_old` until
  DriveLink switches.
  - `LinkSlave` accepts `L_new` (at the new epoch) or `L_old` on RX and switches
    its reply layout to `L_new` on the first valid `L_new` command.
  - START applies a newly accepted CONFIGURE first; without one, a START for the
    epoch already started (pending or switched to) is idempotent `Ok`.
  - While a switch is pending, `L_old` replies carry zero channel fields and fault
    bits (the old channels are closed; DriveLink ignores them until it switches).
- **Closed-loop mailbox:** an accepted CONFIGURE holds the initial snapshots for
  its closed-loop channels, and START requires all of them. Live gains and resets
  acknowledge after the addressed channel's due tick. The latest completion per
  operation and channel covers retries without a second update or reset. A dropped
  session clears in-flight operations.
- **Mailbox replies:** every response goes out through one helper that sends what
  its encoder wrote, or nothing when the encoder wrote nothing. CONFIGURE and
  START share their first checks (body decoded, else `Malformed`; no motor
  released, else `WrongState`).
- **Dropping the configuration:** an empty command once a configured wire layout
  has run, or any command with `kNewSession` while a configuration is started
  (switched to or not), drops it: channels closed, watchdog latch cleared. Both
  mean DriveLink rebooted or restarted its session.

### Bad frames

- **Wrong epoch:** a command for another epoch counts in
  `cyclic_epoch_mismatches` and its `SEQ` is echoed, but it neither feeds the
  watchdog nor drives anything, so a DriveLink stuck on the wrong epoch trips the
  watchdog after `timeout_ms`.
- **Unexpected packed:** an unexpected packed transfer decodes only the cyclic
  command, ignores trailing bytes, increments `stats().unexpected_packed`, and
  leaves the mailbox state untouched.

## Program hook ([program_handler.hpp](include/drivelink/aux_common/program_handler.hpp))

`LinkSlave(board, identity, hal, program)` takes an optional `ProgramHandler`
(aux_controller/D-27), which answers ENTER_BOOTLOADER and the five update requests
(`0x07`..`0x0C`) and says what HELLO reports (`program`). Without one, `LinkSlave`
answers the six `UNSUPPORTED` (the S3 aux, which has no bootloader).

- **The app** passes an `AppProgramHandler` over its target's `BootloaderEntry`.
  ENTER_BOOTLOADER is answered, and once the master has acknowledged the answer's
  last fragment the entry sets the request word and resets the MCU. `LinkSlave`
  refuses ENTER_BOOTLOADER (`WrongState`) while a started configuration has a
  motor released, as it refuses CONFIGURE; the app refuses the update requests
  (`WrongState`).
- **The bootloader** ([`../bootloader/`](../bootloader/README.md)) passes its
  `Updater`. HELLO reports `program = 1` with no channels, and `LinkSlave` refuses
  CONFIGURE, START and the closed-loop requests (`WrongState`). The handler's
  `poll()` runs from `LinkSlave::poll()`, so its flash work is sliced between
  exchanges.

## Tests

[`../test/native/`](../test/native/) (the `aux-native` check). The shared harness
(`FakeBus`, `FakeHal`, test boards) is in
[`../test/support/`](../test/support/README.md).

## Open points

Undecided for the whole aux controller, link and DriveLink side included. A wire or
safety change among them is agreed with the user first.

- **Board:** the PCB's maximum SPI clock (two devkits on jumper wires ran clean to
  60 MHz), and the pin budget of a board with both an SPI and an I2C aux bus (10 pins
  with one aux each).
- **Tuning over I2C:** whether closed-loop motors need a capture ring on the aux at
  `control_hz` (a capture wire change), once tuning at the bus rate has been tried.
- **Closed-loop extensions:** a current loop, feedforward or position limits, and how
  they stay shared with `controller.cascade_pid`.
- **Setpoint age:** how the aux judges it, if DriveLink's command watchdog and the force
  bits turn out too coarse.
- **Odometry:** how logic on DriveLink gets a closed-loop aux motor's position and
  velocity. Refs check categories, so `controller.aux_cascade_pid` can't serve a
  `feedback` ref. Either refs check interfaces (a definitions and generator change), or
  there is a companion feedback instance.
- **Brake or coast** for aux motors, if the PCB's drivers support it. The local motor
  type has no such param either.
- **Not built:** GPIO and ADC channels, and UART/RS485 and CAN transports.
