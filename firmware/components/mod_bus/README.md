# Bus modules

The bus APIs that aux link nodes and I²C register devices use, and the bus module types
([aux controller design](../../../plans/aux_controller/design.md) §4.1, §4.3, §4.8).
Runtime settings come from the type YAML; there is no Kconfig.

| Type | Generated reference | Definition | Registered by |
|---|---|---|---|
| `bus.sim` | [bus.sim.md](../../../docs/protocol/types/bus.sim.md) | [YAML](../../../protocol/defs/bus.sim.yaml) | native tests and vdev |
| `bus.spi` | [bus.spi.md](../../../docs/protocol/types/bus.spi.md) | [YAML](../../../protocol/defs/bus.spi.yaml) | ESP32-S3, STM32H723 |
| `bus.i2c` | [bus.i2c.md](../../../docs/protocol/types/bus.i2c.md) | [YAML](../../../protocol/defs/bus.i2c.yaml) | ESP32-S3, STM32H723 |

Diagnostic codes are in [diag codes](../../../docs/protocol/diag-codes.md).

## The bus API ([`bus.hpp`](include/mod_bus/bus.hpp))

A bus instance hands out `mod_bus::Bus` through
`Instance::queryInterface(kBusInterface)`. A node (`link.aux`) gets it through
its `bus` ref in `start()`; refs share a loop, so the bus and its nodes run in
one loop.

- `framing()`: how the bus carries the aux link's frames, SPI (padded to `L`,
  one full-duplex transaction) or I2C (a write, a repeated start and a read).
  The geometry is `drivelink::protocol::aux_link`'s
  [transfer.hpp](../../../protocol/include/drivelink/protocol/aux_link/transfer.hpp).
- `attach(node_id)` claims a node id at start: false if the bus cannot reach
  it or another node holds it. `detach(node_id)` gives it back, only when the
  node's own start fails afterwards. A node never calls its bus when it is
  destroyed: the core destroys instances in layout order, so the bus may be
  gone.
- `start(node_id, tx, rx_len)` starts one exchange (at the node's end of
  tick); `poll(node_id)` returns its result at the next tick: `Pending`,
  `Done` with the bytes read, or `Failed` (no acknowledge, a timeout, a
  driver error), and when the bus started it on the wire (`start_us` on the
  `core_os::nowUs()` clock). One exchange per node at a time. A queued bus
  copies `tx` before returning, and `rx` stays valid until the node's next
  `start`. A node polls a
  `Pending` exchange again each tick and starts no new one until it ends, so
  a bus may retire a finished transaction in `poll` (SPI's zero-timeout
  fetch). At most
  `kMaxExchangeBytes` (276 for aux link v4) either way.
- `exchangeTimeUs(tx_bytes, rx_bytes)` estimates one exchange for the
  node's automatic timeout. `setBudget()` supplies the node's worst packed
  lengths to the hardware bus. `checkedReply()` reports whether the cyclic
  frame decoded, independently of whether the link accepts its sequence.

Rules: `start` and `poll` follow the loop's rules. On a real-time loop
neither blocks nor allocates (SPI queues and fetches with zero timeout); a bus
on a non-real-time loop may block in `start` for a bounded time (I2C), so the
result is ready at the next `poll`.

## I²C register devices

[`I2cRegisters`](include/mod_bus/i2c_registers.hpp) is the synchronous
interface for `imu.i2c`. It supports standalone writes and writes followed
by repeated-start reads, with the bus clock and timeout. The bus owns the
address table and rejects the same 7-bit address across both interfaces.
Acquisition and rollback happen during client startup. A client can service a
pending bus fault once before loop ticks begin, then retry its initialization
if recovery succeeds. Recovery reattaches all active clients and drops inactive
claims once the driver releases their handles. An aborted register transfer with
both lines released does not open the aux malformed-reply window. That window
uses aux frame evidence.

### The register client ([`i2c_register_client.hpp`](include/mod_bus/i2c_register_client.hpp))

Shared by any register device on `bus.i2c` (imu_i2c/D-26):

- `RegisterDevice` is the blocking register interface a device driver uses:
  `read(reg, out)`, `write(reg, bytes)` and `delayMs(ms)`. Only a
  non-real-time module's start, tick and acknowledged paused action may
  call it. Waits are tick-rounded (10–20 ms requested becomes 20–30 ms
  per wait at 100 Hz).
- `I2cRegisterClient` implements it over `I2cRegisters` for one address.
  A write sends the register byte and up to `kMaxRegisterWriteBytes` (22)
  payload bytes in one transfer from a fixed buffer; an empty or longer
  payload is refused with -1 before any bus access. A read sends one
  register-select byte, then reads after a repeated START.
- `resolveI2cRegisters(ctx, ref)` returns the `I2cRegisters` behind a
  `bus.i2c` ref, or null when the ref is unset or the target has none.
  The module reports `InitFailed` itself.
- `startRegisterClient(bus, address, sample_bytes, bus_stage, init)` runs
  the start sequence: attach the address with its per-tick read budget,
  run `init(stage)`, run it once more if init failed and
  `recoverStartupFault()` restored the bus, and detach if it still fails.
  It returns the error with `bus_stage` for an attach failure or the stage
  init reported. `init` is called in place: no `std::function`, no
  allocation.

[Native tests](../../test/native/tests/test_i2c_register_client.cpp) cover
the sequence and the transfers over a scripted `I2cRegisters`.

## Hardware buses

Both bus modules use the [shared master interfaces](../bus_master/README.md)
with the [ESP-IDF backend](../../platforms/esp_idf/bus_master_idf/README.md)
or the [STM32 backend](../../platforms/stm32/bus_master/README.md).
Both hold their optional BOOT0 low during operation. At the end of
module ticks the core measures elapsed runtime. The bus adds the packed
estimates for every attached client and raises `BusOverloaded` when the sum
exceeds half the remaining period. Sampling continues while armed and the
condition clears after one second of consecutive in-budget ticks. It blocks
ARM. Full loop runtime includes exchanges for the overrun diagnostics.
The BNO055 reads during the regular tick. Its bus credits the smaller of the
measured and reserved transfer times against the pre-end runtime in its own
budget check. Excess time, such as clock stretching, still reduces the time
left for that bus. Startup and paused-action transfers are outside this check.

- **SPI** uses the unit its `unit` names (2 or 3 on the S3: SPI2 or
  SPI3; multi_controller/D-87), one hardware CS per configured slot, with mode 0 at 10 MHz
  by default. SPI3 provides up to three CS slots; a fourth fails the
  controller stage. The S3 driver clocks full-duplex into allocated internal DMA
  buffers, with the existing aligned packed geometry. The loop queues and
  fetches with zero timeout. A falling CS GPIO interrupt timestamps each
  exchange. If the edge cannot be matched to the result, the start time is
  unavailable. Estimates use the selected clock plus 26 µs (measured on
  the S3; the H723 bench checks it against the loop budget, M11). The SPI
  and CS interrupt handlers run from IRAM. On the H723, `unit` is 1 to 5
  (SPI6 is refused), each slot's CS is a GPIO driven by the
  [STM32 master](../../platforms/stm32/bus_master/README.md), up to four
  slots per unit, and the start timestamp is taken as CS falls. The H723
  reports DMA transfer errors and incomplete RX drains in `DmaErrors`.
- **I2C** owns the I2C unit its `unit` names (0 or 1 on the S3, 1 to 5 on
  the H723; `port` before multi_controller/D-87). The conflicting bus starter reports the
  unit and current owner's type and instance in `InitFailed`. The blocking
  driver transfers at the configured clock, 400 kHz by default.
  The transfer wait is rounded up with an added tick. The timestamp is call
  time plus the platform's call-to-START time
  (`bus_master::kI2cCallToRequestUs`: 33 µs measured on the S3, an
  estimate on the STM32). Estimates count the address and framing bits plus
  130 µs. Aux addresses are 0x08–0x77, excluding the STM32F411 ROM address
  0x39. A BNO055 uses 0x28 or 0x29. Use board pull-ups for an attached aux.
- **I2C recovery** runs on the owning loop. A stuck line raises `BusFault`.
  The bus retains the port claim, closes the controller and uses open-drain GPIO to
  clock up to nine pulses and send STOP when the lines permit. It reopens
  and clears `BusFault` once both lines are released and the driver is ready.
  A reply window starts after a transfer abort or recovery and lasts at
  least 250 ms and three loop periods. A valid current-window reply from
  any node cancels it. Malformed-only replies trigger controller and handle
  re-creation when the window expires. An absent target contributes no
  reply evidence. Re-creation attempts are spaced at least one second
  apart. ESP-IDF can group NACK, timeout and arbitration loss in an aborted
  transfer status. On the H723, `BusErrors` counts cleared BERR flags and
  `UnitResets` counts peripheral resets after an I2C timeout or arbitration
  loss. These counters and `DmaErrors` are available through `diag-entries`.

## bus.sim ([`src/sim/`](src/sim/bus_sim.cpp))

A simulated bus for the native tests and vdev. Its definition is in
`protocol/defs`, so a device lists it in
GetTypes, but the firmware does not register it: adding one on a device fails
with `NoFactory`.

- Each node that attaches gets its own simulated aux: the aux firmware's
  common code (`drivelink::aux_common::LinkSlave`, from
  [aux_controller/common](../../../aux_controller/common/README.md)) on a
  built-in ESP32-S3-like board (GPIO 1..18, each a motor PWM, DIR, encoder
  pin or servo; GPIO 18 unsafe at reset; 6 MCPWM, 8 LEDC on 4 timers, 4 PCNT)
  with a simulated HAL. It reports this firmware's VERSION
  (`core_os::firmwareVersion()`), so the link comes up.
- Like a real aux, it answers with the reply it prepared before the request:
  SPI clocks zeros past it, I2C reads 0xFF filler. A missing aux clocks zeros
  on SPI and does not acknowledge its I2C address (`Failed`).
- `transport` (spi or i2c, `reboot_required`) picks the framing. Node ids
  are 0..15 with SPI framing and 0x08..0x17 with I2C (an aux address must be
  a valid I2C address).
- `present_mask` (live): bit n is the aux at the bus's n-th node id. Clearing
  it removes that aux; setting it boots a fresh one, with a new session id
  and every output off. The bus applies it at its tick, which comes before
  its nodes' ticks.
- `loss_permille` (live) drops that share of exchanges, deterministically
  (every n-th: the same pattern every run), as an absent aux would answer.
- The exchange-time estimate: SPI at 10 MHz plus 26 µs, I2C at 400 kHz
  (nine bits a byte, the addresses and starts) plus 33 µs.
- `simChannel()` and `setSimEncoder()` ([`bus_sim.hpp`](src/sim/bus_sim.hpp))
  read what a simulated aux drives and set what its encoders count, for tests
  and vdev's plant, on the first running bus.sim (the next one once it is
  destroyed). Any thread but a loop's tick may call them: they take a lock
  that only bus.sim's start, `attach`, `detach` and destructor take, never
  its tick, and the simulated HAL is atomics.
- Real-time safe: each simulated aux is built in place at attach, so neither
  `present_mask` changes nor exchanges allocate in the loop.
- The simulated aux supports 125–1000 Hz control rates. It services
  expired control deadlines on the simulated clock between transfers,
  including on ticks with dropped transfers. It interpolates closed-loop
  encoder counts across each elapsed interval to sample the plant at its
  control deadlines. It bounds the work after a scheduler stall and counts
  the remaining deadlines as missed.
