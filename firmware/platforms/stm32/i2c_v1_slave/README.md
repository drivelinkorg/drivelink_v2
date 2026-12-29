# STM32 I2C v1 target

`stm32_i2c_slave` runs the older STM32 I2C IP (the F1/F2/F4/L1 "v1" I2C: CR1,
CR2, OAR1, DR, SR1, SR2) as an interrupt-driven 7-bit target (slave). The F411
aux runs its I2C link on it (I2C2 on PB10/PB3, aux_controller/D-18,
aux_controller/D-19). The H7's I2C is another IP
([`i2c_v2/`](../i2c_v2/README.md)). The driver knows nothing of the aux link: the
caller gives it reply bytes and takes received requests.

## Source map

| File | Holds |
|---|---|
| [`slave.hpp`](include/stm32_i2c_slave/slave.hpp) | The register driver |
| [`i2c_v1_bits.hpp`](priv_include/stm32_i2c_slave/i2c_v1_bits.hpp) | The register bits |
| [`i2c_v1_regs.hpp`](regs/stm32_i2c_slave/i2c_v1_regs.hpp) | The register block. The register-model test puts its own block of that name in front of it |
| `src/units_<line>.cpp` | Each unit's register base, RCC enable and reset bit, and event and error interrupts. It checks the register layout and bits against CMSIS at compile time |
| [`slave_buffers/`](../slave_buffers/README.md) | The shared buffer ownership: two TX, two RX, and `fillTx()` |

The target names the unit table in `DRIVELINK_STM32_I2C_SLAVE_UNITS`; the F411
uses `units_f411.cpp` (I2C2).

## An exchange

The master writes the request, repeats START and reads the reply.

- **On:** the unit stays off (PE=0, its address not acknowledged) until the first
  `commitReply()`. Then:
  - CR2 gets FREQ (the APB clock in MHz, 4 to 50 for Fast mode) and the event,
    buffer and error interrupt enables;
  - OAR1 gets the 7-bit address (with bit 14 set, as RM0383 asks);
  - FLTR gets the analog filter and a digital filter of 3 APB clocks;
  - CR1 gets PE, then ACK.

  Clock stretching stays on (NOSTRETCH=0, aux_controller/D-18, which is also the
  workaround of ES0287 §2.9.5); general call stays off.
- **Write phase:** ADDR with TRA=0 (cleared by reading SR1 then SR2) starts a
  request in the RX buffer in flight. Each RxNE adds a byte; the first one takes
  the µs timestamp (`first_byte_us`). Bytes past the RX buffer count
  `rx_overflow`.
- **Read phase:** ADDR with TRA=1 takes `match_us`, hands the request to the task
  (with both timestamps, through `on_request`), picks the newest committed TX
  buffer and writes its first byte to DR. SCL stays stretched only from the
  address match until DR holds that byte. TxE (and BTF) feed the rest of the
  buffer, then zeros: a master that reads more gets zeros, never a stretched SCL.
  A request the task hasn't taken by the next one is replaced (`rx_overrun`).

The reply that goes out is the newest committed when the read address matches.
The task commits the reply to request n after the read phase of exchange n began,
so it goes out in exchange n+1, as on SPI.

## Reset at the end of every transfer

At the end of every transfer addressed to the unit, the interrupt resets it
through CR1.SWRST, configures it again and leaves it armed. So the next read
starts at the newest reply's first byte whatever this one did, as every I2C aux
must (aux_controller/D-18).

| End | Meaning |
|---|---|
| AF | The master NACKed the read's last byte: the normal end (STOPF does not follow a NACK) |
| STOPF | A write-only transfer (its bytes are dropped; the reply is kept), or a read that ended without a NACK |
| BERR, ARLO, OVR during its own transfer | A fault, counted |

- A read that sent fewer bytes than the reply counts `partial`: the bytes written
  to DR, less the one still there when DR never emptied.
- The reset at AF comes a few µs before the master's STOP, while RM0383 §18.6.1
  asks for a free bus before SWRST is cleared. The unit then sees BUSY from the
  lines until that STOP. This works on the bench.
- A transfer to another address raises no interrupt, so it never resets the unit;
  a bus error during one is counted and nothing else.

## Stuck bus

The unit has no hardware timeout (aux_controller/D-19). `checkBus()`, which the
link task calls at every wake (1 kHz), resets it when SR2.BUSY has been set with
no byte interrupt, or SCL has read low, for 20 ms (`kReleaseUs`, the S3 aux's
release time).

- The reset lets go of SDA. It counts as `bus_release`; a read it cuts is also
  `partial`.
- While the line stays held it releases again every 20 ms.

## Constraints

- Both interrupts run at priority 5, the highest that may call FreeRTOS (as TIM5,
  USB and the SPI slave's NSS), so neither preempts the other. One handler serves
  both: it reads SR1 once and reads SR2 whenever it found ADDR, so a task-side
  SR2 read (`checkBus()`) never completes an ADDR clear.
- The master sees SCL stretched for the address match's interrupt (entry, the
  buffer hand-off, one DR write): a few µs at 96 MHz. A late interrupt stretches
  longer; nothing else stretches.
- Buffers: two TX of one capacity and two RX of one capacity, each up to 65,535
  bytes, owned by the caller.
- No allocation, logging or blocking anywhere. The task side masks interrupts
  (PRIMASK) for a few dozen cycles at each hand-off and for the stuck-bus reset.

## Counters

`counter(Counter)` reads them in the order the aux's `aux driver:` stats line
prints them (`kCounterNames`):

| Counter | Counts |
|---|---|
| `requests` | Requests handed to the task |
| `partial` | Reads that sent less than the reply |
| `rx_overflow` | Bytes past the RX buffer |
| `rx_overrun` | Requests the task didn't take in time |
| `bus_release` | Stuck-bus resets |
| `berr`, `arlo`, `ovr` | Bus error, arbitration loss, overrun |
| `resets` | Every SWRST: one per own transfer, one per release |

On a healthy link `resets` grows by one per exchange and the others, `requests`
aside, stay at zero.

## Tests

`firmware/test/native/tests/test_stm32_f4_i2c_slave.cpp` runs the driver on a
register model (`stm32_i2c_v1_shim`), with the GPIO helper on the F4 layout. The
model acts as the peripheral (ADDR cleared by SR1 then SR2, STOPF by SR1 then a
CR1 write, the rc_w0 error flags, DR through the shift register, SWRST) and as a
master on its bus. It covers:

- the open and the configured registers;
- a write then read exchange with both timestamps and the reply then zeros, and
  the ADDR clear order;
- a partial read and the next read from the new reply's first byte;
- a write-only transfer, and BERR/ARLO/OVR counted and recovered;
- a reply committed between exchanges, RX overflow and overrun;
- the 20 ms release (not at 19 ms, not with bytes moving, SCL held, mid-read);
- another target's traffic;
- RM0383's [rules](../../../test/native/tests/stm32_model/README.md) for the clock, the filter
  and timing registers, and reads of SR2. A breach fails any case.

The buffer ownership's own tests are in `test_stm32_slave_buffers.cpp`.
