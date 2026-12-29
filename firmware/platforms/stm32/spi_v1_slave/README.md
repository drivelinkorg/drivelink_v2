# STM32 SPI v1 slave

`stm32_spi_slave` runs the older STM32 SPI IP (the F1/F2/F4/F7/L1 "v1" SPI: CR1,
CR2, SR, DR) as a full-duplex DMA slave with hardware NSS, on the F2, F4 and F7
DMA controllers' streams. The F411 aux runs its SPI link on it (SPI2,
aux_controller/D-17). The H7's SPI is another IP
([`spi_h7/`](../spi_h7/README.md)). The driver knows nothing of the aux link: the
caller gives it reply bytes and takes received frames.

## Source map

| File | Holds |
|---|---|
| [`slave.hpp`](include/stm32_spi_slave/slave.hpp) | The register driver |
| `src/units_<line>.cpp` | Each unit's register base, fixed DMA streams and channel, RCC enable and reset bit, interrupts, and the EXTI and SYSCFG bases. It checks the stream addresses and RCC bits against CMSIS at compile time |
| [`slave_buffers/`](../slave_buffers/README.md) | The shared buffer ownership: who owns each of the two TX and two RX buffers, and `fillTx()`, which zero-fills a reply to the length both streams run |

The target names the unit table in `DRIVELINK_STM32_SPI_SLAVE_UNITS`; the F411
uses `units_f411.cpp` (SPI2 on DMA1 stream 3 RX and stream 4 TX, channel 0).

## An exchange

The master's NSS edges drive everything. NSS is also an EXTI input on both edges
(the pin's input stage stays on in AF mode).

- **Armed:** SPI reset, 8-bit, slave, the board's mode, hardware NSS. The RX
  stream (peripheral to memory) and the TX stream (memory to peripheral) run the
  length of the TX buffer they send, in direct mode at very high priority, with
  the transfer and direct-mode error interrupts on. RM0383's order: RXDMAEN, both
  streams on, TXDMAEN (TXE pulls the first byte into DR at once), SPE. So the
  first byte is in DR before NSS can fall.
- **NSS falls:** the timestamp goes into a 16-entry ring (`copyFalls()`), for the
  caller's exchange-start match. With nothing armed (no reply yet, or the re-arm
  still running) the frame is lost and counted `not_armed`.
- **NSS rises:**
  1. SPE off, both streams off, the received length from the RX stream's NDTR
     (RM0383 §9.3.17 asks for the streams first; simulation/D-73);
  2. the SPI reset through RCC (nothing carries over: no half byte, flag or
     queued byte) and both streams' flags cleared;
  3. the finished RX buffer handed to the task;
  4. the SPI armed again with the newest ready reply (or the same one again).

  A frame that arrived while NSS was already low again is counted `not_armed` and
  dropped at its end.
- Resetting at the rise, not the fall, is deliberate: the master clocks one SCK
  period after lowering CS, too soon for a reset at the falling edge.
- **EXTI glitches** at an unchanged level are ignored rather than resetting the
  SPI mid-frame: falling-edge bounce or SCK crosstalk while NSS is still low, or
  an idle/rising-edge bounce with zero bytes clocked while NSS is high. A short
  frame whose fall and rise both ran before the interrupt is still served when RX
  NDTR shows clocked bytes.
- **Errors:** a DMA transfer or direct-mode error (`dma_err`) or an SPI overrun
  or mode fault (`spi_err`) marks the frame bad: it is not handed over, and the
  next rise resets and re-arms everything. The SPI error interrupt is turned off
  until then, so one bad exchange counts once.

## The task side

- `takeFrame()` gives the oldest handed frame until `releaseFrame()`.
- `beginReply()` gives the TX buffer not in flight and `commitReply()` marks it
  ready.
- Between exchanges (NSS high) a committed reply goes out in the next one. It
  arms the slave if nothing is armed (the first reply). Otherwise, since the rise
  re-armed before the task built the reply to that exchange, it is swapped in:
  the same reset and arm as at a rise, the same RX buffer.
- It swaps only while nothing is clocked (no NSS edge pending in EXTI, RX NDTR
  still the armed length). Otherwise, and during an exchange, the next rise arms
  it. So the reply to request n goes out in exchange n+1.
- A frame the task hasn't taken by the next rise is replaced, or, while the task
  holds the other buffer, the newest is dropped. Both count `rx_overrun`.

## Constraints

- NSS (EXTI) runs at priority 5, the highest that may call FreeRTOS (as TIM5 and
  USB); the DMA and SPI error interrupts at 6. The rise's work is bounded: two
  stream disables with a bounded wait, an RCC reset pulse and about twenty
  register writes.
- The master must leave the slave the caller's reply build plus its re-arm time
  between exchanges (a few microseconds at 96 MHz, under PRIMASK on the task
  side). An exchange that starts during the re-arm is a lost cycle
  (`not_armed`), and one that starts before the reply was committed gets the
  reply before it (a sequence miss at the master).
- Buffers: two TX and two RX of one capacity, a multiple of 4 up to 65,535, owned
  by the caller. On the F4 every SRAM is reachable by DMA1 and nothing is cached.
- No allocation, logging or blocking anywhere. The task side masks interrupts
  (PRIMASK) for a few dozen cycles at each hand-off.

## Counters

`counter(Counter)` reads them in the order the aux's `aux driver:` stats line
prints them (`kCounterNames`):

| Counter | Counts |
|---|---|
| `transfers` | Finished exchanges, handed or dropped as overruns |
| `nss_falls` | Falling NSS edges |
| `not_armed` | Exchanges lost with nothing armed or a late arm |
| `rx_overrun` | Frames the task didn't take in time |
| `dma_err`, `spi_err` | DMA errors; SPI overruns and mode faults |

`spiResets()` counts the resets: one per rise and one per reply swapped in.

## Tests

In `firmware/test/native/tests/`:

- `test_stm32_slave_buffers.cpp`: the buffer ownership and `fillTx()`.
- `test_stm32_f4_spi_slave.cpp`: the driver on the
  [F411 register model](../../../test/native/tests/stm32_model/README.md) (ST's `stm32f411xe.h`
  layout and RM0383's rules) with a test unit. It
  covers the open (clocks, pins, EXTI, priorities), the armed registers, a rise
  that resets SPI2 and re-arms with the newest reply, NDTR to length, falls with
  nothing armed, a frame that starts during the re-arm, DMA and SPI errors
  counted and recovered, and an unread frame replaced.
