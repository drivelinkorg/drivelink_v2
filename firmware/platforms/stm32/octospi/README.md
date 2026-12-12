# STM32H7 OCTOSPI indirect transport

`Indirect` owns OCTOSPI1 and the nonmultiplexed OCTOSPIM port 1. The
target supplies its six pin alternate functions and a monotonic clock
and delay function. Configure it before starting other bus users.

Each call runs one bounded SPI transaction through the FIFO. Commands
use single-lane instructions, optional 24-bit addresses and either
single or quad data. The controller uses mode 0 with DQS disabled. It
does not map the flash into the CPU address space or use DMA.
