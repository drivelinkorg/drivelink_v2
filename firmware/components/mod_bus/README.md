# Bus modules

The bus module types, and the bus APIs that aux link nodes and I²C register
devices use. Runtime settings come from the type YAML; there is no Kconfig.

| Type | Generated reference | Definition | Registered by |
|---|---|---|---|
| `bus.sim` | [bus.sim.md](../../../docs/protocol/types/bus.sim.md) | [YAML](../../../protocol/defs/bus.sim.yaml) | Native tests and vdev |
| `bus.spi` | [bus.spi.md](../../../docs/protocol/types/bus.spi.md) | [YAML](../../../protocol/defs/bus.spi.yaml) | Both main controllers, and vdev over simulated auxes |
| `bus.i2c` | [bus.i2c.md](../../../docs/protocol/types/bus.i2c.md) | [YAML](../../../protocol/defs/bus.i2c.yaml) | Both main controllers, and vdev over simulated sensors |

Diagnostic codes are in [diag codes](../../../docs/protocol/diag-codes.md).

## Source map

| Files | Responsibility |
|---|---|
| [`bus.hpp`](include/mod_bus/bus.hpp) | [The bus API](#the-bus-api) of aux link nodes |
| [`rom_access.hpp`](include/mod_bus/rom_access.hpp) | [ROM access](#rom-access), for recovering an aux's bootloader |
| [`i2c_registers.hpp`](include/mod_bus/i2c_registers.hpp), [`i2c_register_client.hpp`](include/mod_bus/i2c_register_client.hpp) | [I²C register devices](#i²c-register-devices) |
| `src/bus_spi.cpp`, `src/bus_i2c.cpp` | [The hardware buses](#hardware-buses), over the [master interfaces](../bus_master/README.md) |
| [`src/sim/`](src/sim/bus_sim.cpp) | [`bus.sim`](#bussim) |

## The bus API

A bus instance hands out `mod_bus::Bus` through
`Instance::queryInterface(kBusInterface)`. A node (`link.aux`) gets it through
its `bus` ref in `start()`; refs share a loop, so the bus and its nodes run in
one loop.

- **`framing()`**: how the bus carries the aux link's frames, SPI (padded to
  `L`, one full-duplex transaction) or I2C (a write, a repeated start and a
  read). The geometry is `drivelink::protocol::aux_link`'s
  [transfer.hpp](../../../protocol/include/drivelink/protocol/aux_link/transfer.hpp).
- **`attach(node_id)`** claims a node id at start: false if the bus cannot
  reach it or another node holds it. **`detach(node_id)`** gives it back, only
  when the node's own start fails afterwards.
- A node never calls its bus when it is destroyed: the core destroys instances
  in layout order, so the bus may be gone.
- **`start(node_id, tx, rx_len)`** starts one exchange (at the node's end of
  tick). One exchange per node at a time, at most `kMaxExchangeBytes` (276 for
  aux link v4) either way. A queued bus copies `tx` before returning, and `rx`
  stays valid until the node's next `start`.
- **`poll(node_id)`** returns its result at the next tick: `Pending`, `Done`
  with the bytes read, or `Failed` (no acknowledge, a timeout, a driver error),
  and when the bus started it on the wire (`start_us` on the `core_os::nowUs()`
  clock). A node polls a `Pending` exchange again each tick and starts no new
  one until it ends, so a bus may retire a finished transaction in `poll`
  (SPI's zero-timeout fetch).
- **`exchangeTimeUs(tx_bytes, rx_bytes)`** estimates one exchange for the
  node's automatic timeout. **`setBudget()`** supplies the node's worst packed
  lengths to the hardware bus.
- **`checkedReply()`** reports whether the cyclic frame decoded, independently
  of whether the link accepts its sequence.

Rules: `start` and `poll` follow the loop's rules. On a real-time loop neither
blocks nor allocates (SPI queues and fetches with zero timeout); a bus on a
non-real-time loop may block in `start` for a bounded time (I2C), so the result
is ready at the next `poll`.

## ROM access

`Bus::romAccess()` hands out `RomAccess`, over which `link.aux` recovers an
aux through its STM32 ROM bootloader (aux_controller/D-44). One node claims the
bus; it runs in the bus's loop like the exchanges.

- **`join(node, resettable)`** at a node's start. `ready(node)` is true when
  every node that joined can hold its aux in reset (aux_controller/D-47). An aux
  no node names is not known here, and must not be on a bus with `boot0`.
- **`claim(node)` / `release()`.** The other nodes see `claimedByOther()`, hold
  their auxes in reset, stop exchanging and confirm with `held()`. The claimant
  raises BOOT0 once `othersHeld()`. `release()` lowers it.
- **`startRom()` / `pollRom()`** run one transfer in the ROM's framing: on SPI
  full duplex at up to 400 kHz on the node's chip select (the ROM needs 15 µs
  between bytes; 312.5 kHz on the H723), on I2C one write or read at 0x39 at the
  bus's clock. SPI needs `spi_mode` 0.
- An I2C ROM transfer blocks its loop for up to 6 ms (`romBlockBytes()`: 256
  bytes at 400 kHz, 64 below), and a ROM that doesn't acknowledge starts no
  [recovery](#i2c-recovery) of the bus. Sensors on the bus keep running.

## I²C register devices

[`I2cRegisters`](include/mod_bus/i2c_registers.hpp) is the synchronous
interface for `imu.i2c`: standalone writes and writes followed by
repeated-start reads, with the bus clock and timeout.

- **Addresses.** The bus owns the address table and rejects the same 7-bit
  address across both interfaces. Acquisition and rollback happen during client
  startup.
- **Startup faults.** A client can service a pending bus fault once before loop
  ticks begin, then retry its initialization if recovery succeeds.
- **Recovery** reattaches all active clients and drops inactive claims once the
  driver releases their handles.
- An aborted register transfer with both lines released does not open the aux
  malformed-reply window. That window uses aux frame evidence.

### The register client

[`i2c_register_client.hpp`](include/mod_bus/i2c_register_client.hpp) is shared
by any register device on `bus.i2c` (imu_i2c/D-26):

- `RegisterDevice` is the blocking register interface a device driver uses:
  `read(reg, out)`, `write(reg, bytes)` and `delayMs(ms)`. Only a non-real-time
  module's start, tick and acknowledged paused action may call it. Waits are
  tick-rounded (10–20 ms requested becomes 20–30 ms per wait at 100 Hz).
- `I2cRegisterClient` implements it over `I2cRegisters` for one address. A
  write sends the register byte and up to `kMaxRegisterWriteBytes` (22) payload
  bytes in one transfer from a fixed buffer; an empty or longer payload is
  refused with -1 before any bus access. A read sends one register-select byte,
  then reads after a repeated START.
- `resolveI2cRegisters(ctx, ref)` returns the `I2cRegisters` behind a `bus.i2c`
  ref, or null when the ref is unset or the target has none. The module reports
  `InitFailed` itself.
- `startRegisterClient(bus, address, budget, bus_stage, init)` runs the
  start sequence: attach the address with its per-tick `RegisterBudget`, run
  `init(stage)`, run it once more if init failed and `recoverStartupFault()`
  restored the bus, and detach if it still fails. It returns the error with
  `bus_stage` for an attach failure or the stage init reported. `init` is
  called in place: no `std::function`, no allocation.

[Native tests](../../test/native/tests/test_i2c_register_client.cpp) cover the
sequence and the transfers over a scripted `I2cRegisters`.

## Hardware buses

Both bus modules use the [shared master interfaces](../bus_master/README.md)
with the [ESP-IDF backend](../../platforms/esp_idf/bus_master_idf/README.md) or
the [STM32 backend](../../platforms/stm32/bus_master/README.md). Both hold their
optional BOOT0 low but during a [ROM recovery](#rom-access).

Their `drive` settings are applied at start and, while disarmed, live. The hook runs in the
bus's loop. An I2C transfer is never on the wire then. An SPI frame may be, and can have
an edge at either level; its CRC covers that.

### Loop budget

- At the end of module ticks the core measures elapsed runtime. The bus adds
  the packed estimates for every attached client and raises `BusOverloaded`
  when the sum exceeds half the remaining period.
- Sampling continues while armed and the condition clears after one second of
  consecutive in-budget ticks. It blocks ARM.
- Full loop runtime includes exchanges for the overrun diagnostics.
- An IMU reads during the regular tick. It reserves a `RegisterBudget`: its
  transfers and the bytes after their register bytes. It changes the budget
  with `setRegisterBudget()` when the loop's period changes what it reads
  (imu_i2c/D-62). The bus credits the smaller of the measured and the reserved
  time of all its transfers in the tick against the pre-end runtime in its own
  budget check. Excess time, such as clock stretching, still reduces the time
  left for that bus.
- Startup and paused-action transfers are outside this check, and so is a
  [ROM recovery](#rom-access): the condition stays as it was while a node has
  claimed the bus.

### SPI

`unit` names the SPI unit (multi_controller/D-87). Transfers use mode 0, at
10 MHz by default. The loop queues and fetches with zero timeout. Estimates use
the real clock plus 26 µs, measured on the S3.

**The real clock** (`Bus::actualClockHz()`, the signal `actual_clock_hz`) is the one the
unit runs at, which can differ from `clock_hz`. The STM32H723 never runs faster than asked.
The ESP32-S3 takes the nearest rate that its divider makes, which can be higher: a board
reports 7.272 MHz for 7 MHz, and by the source of ESP-IDF 5.5.2, 15 MHz gives 16 MHz and
35 MHz gives 40 MHz. Set `clock_hz` so that the real clock suits the aux and its wiring.
The `auto` drive of the bus pins follows the real clock (pin_drive/D-21). It is 0 while not
known, on an S3 bus with no chip select, and `auto` then gives the default level. It is
fixed from start on: `clock_hz` needs a restart, and nothing reopens the unit.

| | ESP32-S3 | STM32H723 |
|---|---|---|
| Units | 2 or 3 (SPI2, SPI3) | 1 to 5 (SPI6 is refused) |
| Chip selects | One hardware CS per configured slot. SPI3 provides up to three slots; a fourth fails the controller stage. | A GPIO per slot, driven by the [STM32 master](../../platforms/stm32/bus_master/README.md); up to four slots per unit |
| Start timestamp | A falling CS GPIO interrupt. If the edge cannot be matched to the result, the start time is unavailable. | Taken as CS falls |
| Transfer | Full-duplex into allocated internal DMA buffers, with the aligned packed geometry. The SPI and CS interrupt handlers run from IRAM. | DMA transfer errors and incomplete RX drains count in `DmaErrors` |

### I2C

- **Unit.** `unit` names it (multi_controller/D-87): 0 or 1 on the S3, 1 to 5
  on the H723. The conflicting bus starter reports the unit and current owner's
  type and instance in `InitFailed`.
- **Timing.** The blocking driver transfers at the configured clock, 400 kHz by
  default. The transfer wait is rounded up with an added tick. The timestamp is
  call time plus the platform's call-to-START time
  (`bus_master::kI2cCallToRequestUs`: 33 µs measured on the S3, 5 µs estimated
  on the STM32). Estimates count the address and framing bits plus 130 µs.
- **Addresses.** Aux addresses are 0x08–0x77, excluding the STM32F411 ROM
  address 0x39. An IMU's come from its
  [model](../mod_imu_i2c/README.md#the-model-interface). Use board pull-ups for
  an attached aux.

### I2C recovery

Recovery runs on the owning loop.

1. A stuck line raises `BusFault`.
2. The bus retains the port claim, closes the controller and uses open-drain
   GPIO to clock up to nine pulses and send STOP when the lines permit.
3. It reopens, sets the pins' `drive` again, and clears `BusFault` once both lines are released and the driver
   is ready.

**The reply window** starts after a transfer abort or recovery and lasts at
least 250 ms and three loop periods.

- A valid current-window reply from any node cancels it.
- Malformed-only replies trigger controller and handle re-creation when the
  window expires. An absent target contributes no reply evidence.
- Re-creation attempts are spaced at least one second apart.

ESP-IDF can group NACK, timeout and arbitration loss in an aborted transfer
status. On the H723, `BusErrors` counts cleared BERR flags and `UnitResets`
counts peripheral resets after an I2C timeout or arbitration loss, and those
that clear a BUSY left set before a transfer. These counters and `DmaErrors` are
available through `diag-entries`.

## bus.sim

A simulated bus for the native tests and vdev. Its definition is in
`protocol/defs`, so a device lists it in GetTypes, but the firmware does not
register it: adding one on a device fails with `NoFactory`.

- **The simulated aux** ([`sim_aux.hpp`](src/sim/sim_aux.hpp); vdev's
  [SPI auxes](../../../host/vdev/README.md#simulated-spi-auxes) are built from it too, on real aux boards).
  Each node that attaches gets its own: the aux
  firmware's common code (`drivelink::aux_common::LinkSlave`, from
  [aux_controller/common](../../../aux_controller/common/README.md)) on a
  built-in ESP32-S3-like board (GPIO 1..18, each a motor PWM, DIR, encoder pin
  or servo; GPIO 18 unsafe at reset; four drive levels, but no `very_high` on
  GPIO 17, MISO, SDA and SCL; 6 MCPWM, 8 LEDC on 4 timers, 4 PCNT) with
  a simulated HAL. It reports this firmware's VERSION
  (`core_os::firmwareVersion()`), so the link comes up.
- **Its program.** The aux boots an image from RAM flash through the F411
  [bootloader](../../../aux_controller/bootloader/README.md)'s own code
  (`src/sim/sim_aux_program.cpp`), so it takes
  [aux updates](../../../docs/protocol/aux-update.md): a factory image of this
  firmware's version, `sim_spi` on board 0xF010 or `sim_i2c` on 0xF011. Its
  VERSION is the installed image's. `present_mask` is its power: an update cut
  by it leaves the aux in its bootloader.
- **Its ROM bootloader.** BOOT0 is always wired. A node's NRST (`nrst`, any pin)
  resets its aux, and with BOOT0 high the aux runs a simulated F411 ROM
  bootloader (`src/sim/sim_stm32_rom.cpp`: Get ID, Read, Write and Erase Memory
  in ST's SPI and I2C framing) over its bootloader's two sectors of 2 KB. Its bootloader
  images are `sim_boot_spi` and `sim_boot_i2c`. They are never executed: with
  the sectors erased the aux doesn't start, with anything in them it does.
- **Replies.** Like a real aux, it answers with the reply it prepared before
  the request: SPI clocks zeros past it, I2C reads 0xFF filler. A missing aux
  clocks zeros on SPI and does not acknowledge its I2C address (`Failed`).
- **`transport`** (spi or i2c, `reboot_required`) picks the framing. Node ids
  are 0..15 with SPI framing and 0x08..0x17 with I2C (an aux address must be a
  valid I2C address).
- **`present_mask`** (live): bit n is the aux at the bus's n-th node id.
  Clearing it removes that aux; setting it boots a fresh one, with a new session
  id and every output off. The bus applies it at its tick, which comes before
  its nodes' ticks.
- **`loss_permille`** (live) drops that share of exchanges, deterministically
  (every n-th: the same pattern every run), as an absent aux would answer.
- **The exchange-time estimate:** SPI at 10 MHz plus 26 µs, I2C at 400 kHz
  (nine bits a byte, the addresses and starts) plus 33 µs.
- **Test access.** `simChannel()`, `simLinkDrive()` and `setSimEncoder()`
  ([`bus_sim.hpp`](src/sim/bus_sim.hpp)) read what a simulated aux drives and
  set what its encoders count, for tests and vdev's plant, on the first running
  bus.sim (the next one once it is destroyed). Any thread but a loop's tick may
  call them: they take a lock that only bus.sim's start, `attach`, `detach` and
  destructor take, never its tick, and the simulated HAL is atomics.
- **Real-time safe:** each simulated aux is built in place at attach, so
  neither `present_mask` changes nor exchanges allocate in the loop.
- **Control rates** of 125–1000 Hz are supported. The simulated aux services
  expired control deadlines on the simulated clock between transfers, including
  on ticks with dropped transfers. It interpolates closed-loop encoder counts
  across each elapsed interval to sample the plant at its control deadlines. It
  bounds the work after a scheduler stall and counts the remaining deadlines as
  missed.
