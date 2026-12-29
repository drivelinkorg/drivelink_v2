# STM32 USART driver

`stm32_usart` is a byte driver for the STM32 USART/UART IP with its 16-byte
FIFOs and interrupts, no DMA (multi_controller/D-172). Its one user is the
H723's UART host link,
[`uart_link.cpp`](../../../targets/stm32h723/src/uart_link.cpp). One `Usart` owns
one unit at 8N1 with 16x oversampling. The caller owns the pins.

## Source map

| File | Holds |
|---|---|
| [`usart_math.hpp`](include/stm32_usart/usart_math.hpp) | `usartBaud()`, pure arithmetic |
| [`ring.hpp`](include/stm32_usart/ring.hpp) | A lock-free single-producer, single-consumer byte ring. The interrupt handler is one side of each ring |
| [`usart.hpp`](include/stm32_usart/usart.hpp) | The driver. Each ring is 4 KiB (`kRxRingBytes`, `kTxRingBytes`), held in the `Usart` |
| `src/usart_units_<line>.cpp` | Each unit's register base, bus enable bit and IRQ |

- The target names the unit table in `DRIVELINK_STM32_USART_UNITS`. The H723 uses
  `usart_units_h72x.cpp`, which covers USART1/2/3/6/10 and UART4/5/7/8/9. The
  table checks the driver's register names
  ([`usart_regs.hpp`](priv_include/stm32_usart/usart_regs.hpp)) against CMSIS.
- Without the variable, only the INTERFACE `drivelink_stm32_usart_math` target
  exists (native tests).

## Clocks and baud rate

- `setClocks(apb1_group_hz, apb2_group_hz)` gives the kernel clocks from the
  clock summary at boot: USART234578SEL for the APB1 units, USART16910SEL for the
  APB2 ones. A unit whose clock is 0 is refused.
- `usartBaud(kernel_hz, baud)` gives `BRR = round(kernel / baud)` (OVER16,
  PRESC 0), the rate it makes and its error. It refuses a BRR outside 16 to
  0xFFFF and an error above 2 % (`kMaxBaudErrorPpm`).
- At the 120 MHz reset kernel clock every link rate from 115200 to 3 Mbaud is
  exact or under 0.01 %.

## Open and close

`open(unit, baud, configure_pins, ctx, wake, ctx)`:

1. claims the unit and resets it through RCC;
2. sets BRR, the receiver timeout (`kRxTimeoutBits`, 20 bit times: two characters
   of quiet line) and the FIFO thresholds (RX half, TX empty);
3. enables the unit (TX idles high);
4. only then calls `configure_pins`, so the pin never shows a low glitch when it
   becomes the alternate function;
5. flushes the RXFIFO, clears the flags and enables the IRQ at `kIrqPriority`
   (5, the USB link's).

`close()` disables the IRQ and the unit and releases the claim. The pins stay as
they are: the owner returns them to analog.

## Receive, send, errors

- **Receive:** the RXFIFO threshold and the receiver timeout interrupt. The
  handler moves the whole RXFIFO into the RX ring (at most 32 bytes per entry)
  and calls `wake`. `read()` takes from the ring.
- **Send:** `write()` queues a whole buffer or nothing. Under a short interrupt
  mask it fills the TXFIFO and enables the TXFIFO-empty interrupt while bytes
  remain. The handler refills 16 bytes at a time and disables the interrupt once
  the ring is empty. `txIdle()` is true once TC is set and the ring is empty.
- **Errors:** an overrun (ORE) or a full RX ring reads as `kErrorOverflow`; a
  framing, noise or parity error as `kErrorLine`. The handler clears and counts
  them (`counters()`). Bytes already in the ring stay for the shared scanner.
  `takeErrors()` hands the bits to the reader once.

## Constraints

No call allocates or waits. One task reads and one task writes.

## Tests

In `firmware/test/native/tests/`:

- `test_stm32_usart_math.cpp`: every link rate at 120 MHz, the BRR limits, the
  HSI and CSI kernel clocks, and the ring.
- `test_stm32_usart_driver.cpp`: the driver on the
  [H723 register model](../../../test/native/tests/stm32_model/README.md), which holds it to
  RM0468's rules, with a line model of both FIFOs. It covers the open checks
  and register values, RX by threshold and by timeout, each error kind, RX ring
  overflow, the all-or-nothing TX and its refill, and close and reopen.
