# STM32H7 OCTOSPI indirect transport

`Indirect` is the [`nor/`](../nor/README.md) `Transport` of the H723: one
bounded SPI transaction per call, through the FIFO of OCTOSPI1.

- It owns OCTOSPI1 and the nonmultiplexed OCTOSPIM port 1. `start()` refuses
  while OCTOSPI2's clock is on.
- The target supplies the alternate functions of the six pins (CLK, NCS, IO0 to
  IO3), the prescaler, a monotonic clock and a delay function. Start it before
  other bus users.
- Commands use a single-lane instruction, an optional 24-bit address and single
  or quad data, in mode 0 SDR with DQS off. The flash is not mapped into the CPU
  address space, and there is no DMA.

## Recovery

- After an error or a timeout, the driver drains outstanding bus accesses, then
  requests ABORT.
- If the abort doesn't reach idle within its deadline, the driver resets
  OCTOSPI1 and reports it stopped. The owner must start it again and probe the
  flash before any further command.

## Errata

[STM32H72xx/73xx errata ES0491](https://www.st.com/resource/en/errata_sheet/es0491-stm32h72xx73xx-device-errata-stmicroelectronics.pdf)
sections 2.8.4–2.8.12 apply to changes in the bus mode or transaction setup.
The transport therefore keeps to one nonmultiplexed controller, mode 0 SDR, no
DQS, and an eight-clock instruction phase even on addressless reads.

## Tests

None natively. `fw-h723` builds it, and the `selftest` bench image exercises the
NOR through it.
