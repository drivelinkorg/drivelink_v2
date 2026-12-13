# STM32H7 OCTOSPI indirect transport

`Indirect` owns OCTOSPI1 and the nonmultiplexed OCTOSPIM port 1. The
target supplies its six pin alternate functions and a monotonic clock
and delay function. Configure it before starting other bus users.

Each call runs one bounded SPI transaction through the FIFO. Commands
use single-lane instructions, optional 24-bit addresses and either
single or quad data. The controller uses mode 0 with DQS disabled. It
does not map the flash into the CPU address space or use DMA.

[STM32H72xx/73xx errata ES0491](https://www.st.com/resource/en/errata_sheet/es0491-stm32h72xx73xx-device-errata-stmicroelectronics.pdf)
sections 2.8.4–2.8.12 apply to changes in the bus mode or transaction setup.
This transport uses a single nonmultiplexed controller, mode 0 SDR, no DQS,
and an eight-clock instruction phase even on addressless reads.

Recovery drains outstanding bus accesses before requesting ABORT. If the
abort fails to reach idle within its deadline, the driver resets OCTOSPI1
and reports it stopped. Its owner must start it again and reprobe the flash
before issuing further commands.
