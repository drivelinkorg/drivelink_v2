# STM32 register models with hardware rules

The native tests run the STM32 drivers on registers in host memory. These models act as the chip would on a register
access and hold a driver to the reference manual's rules of order and waiting (simulation/D-37, simulation/D-72).
Breaking a rule fails the test case.

| Folder | Holds |
|---|---|
| `stm32_model/` | What the chips share: `HookedReg`, the rule list, the DMA streams and timers, and the cases for their rules |
| `stm32_h7_model/` | The H723: GPIO, RCC, SYSCFG, SPI, DMA, DMAMUX, I2C, TIM and USART. Also an I2C bus with a slave (`i2c_bus.hpp`) and an SPI loopback (`spi_loop.hpp`) |
| `stm32_f4_model/` | The F411: SPI, DMA and TIM in ST's own header, whose layout is checked at compile time. The model of its I2C slave is in `test_stm32_f4_i2c_slave.cpp`, on `stm32_i2c_v1_shim/` |

## In a test

- Put a `Session` first in the fixture, before the drivers. It resets the chip, and at the end it fails the case for each breach.
- Read a register with `.value` in a check. A plain read counts as an access: it needs the clock and can change the chip.
- `hw_rules::take(rule)` says whether a rule was broken and removes the breach, for a case that breaks it on purpose.
- What sits outside the chip is an `Outside` (H723): a bus, a line or a log. `drive()` holds a pin at a level, `advance()` lets time pass.
- A write that breaks a rule leaves the register as it was. These breaches are noted, and the write goes in: the two SPI DMA
  orders, `spi.config-while-on` on the F411, `i2c.pe-low-time` (PE is set, but the unit wasn't reset), `i2c.sr2-read`,
  `tim.update-before-start` and `tim.encoder-setup`.

## Rules

In `rules.hpp` of each chip, each with its section. `test_stm32_h7_rules.cpp`, `test_stm32_f4_rules.cpp` and
`test_stm32_f4_i2c_slave.cpp` break and keep each one.

| Rule | H723: RM0468 Rev 3 | F411: RM0383 Rev 4 |
|---|---|---|
| `rcc.clock`: the unit's clock is on | §8.5.10 | §2.1 |
| `spi.config-while-on`: the setup changes only with SPE=0 | §55.11.1, §55.11.3, §55.11.4 | §20.3.1, §20.5.1 |
| `spi.tsize-while-on`: TSIZE changes only with SPE=0 | §55.11.2 | |
| `spi.dma-start-order`: RXDMAEN, the streams, TXDMAEN, SPE | §55.4.14, **off** | |
| `spi.dma-close-order`: the streams are off before SPE | §55.4.14, §15.3.19, **off** | §9.3.17, **off** |
| `dma.config-while-on`: a stream's setup changes only once EN reads 0 | §15.3.19, §15.5.5 to §15.5.10 | §9.3.17, §9.5.5 to §9.5.10 |
| `dma.flags-before-enable`: flags cleared before EN | §15.3.19, §15.5.5 | §9.3.17, §9.5.5 |
| `i2c.pe-low-time`: CR1 is read between PE=0 and PE=1 (the read of a read-modify-write counts) | §52.4.6 | |
| `i2c.config-while-on`: timing and filters change only with PE=0 | §52.4.5, §52.7.1, §52.7.5 | §18.3.5, §18.6.8 to §18.6.10 |
| `i2c.cr2-while-start`: address, direction and NBYTES stay while START is set | §52.7.2 | |
| `i2c.txdr-needs-txe`: TXDR is written only with TXE=1 | §52.7.11 | |
| `i2c.sr2-read`: SR2 is read only with ADDR found set or STOPF clear | | §18.6.7 |
| `tim.ccxs-while-on`: a channel changes direction only with CCxE=0 | §43.4.7 to §43.4.10, §44.4.7 to §44.4.10 | §12.4.7, §12.4.8, §13.4.7, §13.4.8 |
| `tim.update-before-start`: UG before the counter starts | §43.3.11, §44.3.9 | §12.3.10, §13.3.9 |
| `tim.encoder-setup`: ARR before the start; on the H723's TIM1 and TIM8 no prescaler | §43.3.22, §44.3.15 | §12.3.16, §13.3.12 |
| `usart.config-while-on`: frame, FIFO mode, baud rate and prescaler change only with UE=0 | §53.8.1 to §53.8.5, §53.8.14 | |

**Off** means that the driver breaks the rule today. A breach is noted but fails nothing (simulation/D-73), and one case in the
driver's test expects it. Whoever fixes the driver turns the rule on and drops that case:

- The H723 SPI master turns the RX stream on before RXDMAEN, and clears SPE before it stops the streams.
- The F411 SPI slave clears SPE before it stops the streams at the end of an exchange.

## What the models can't see

- **Plain registers:** the drivers take references to some registers, so the model can't see each write. On every hooked access (on the
  F411 those of a timer) and at the session's end it looks at these:
  - GPIO's MODER, OTYPER, OSPEEDR, PUPDR and AFR, and SYSCFG's CCCSR (H723): the clock.
  - The timers' DIER, CCMRx, RCR and CCRx: the clock and CCxS.

  A write made with the clock off goes back then. It goes unnoticed if the clock comes on before the model looks. A clock that goes
  off before the model has looked at a correct write is reported. No other plain register is watched.
- **DMAMUX clock:** RM0468 gives the multiplexer no enable bit, so the model asks for the clock of DMA1 or DMA2, whichever stream it serves.
- **RCC resets:** a reset pulse doesn't put a unit's registers back.
- **The delay after a clock enable** (ES0287 §2.2.7 on the F411). The rule checks only that the clock is on.
- **Real time:** I2C, SPI and USART take none. A cleared DMA stream reads EN=1 once more. Each read of CNT passes 8 timer ticks, and a
  pull-up needs 5 µs, an assumption for about 40 kΩ and a cable.
- **Timer inputs:** only PA0, PA1, PA6, PA7, PB4 and PB5 of the H723 reach a timer, and an encoder counts each edge whatever its prescaler.
- **Preloaded RCR and CCRx:** `tim.update-before-start` looks only at the prescaler and the period.
- **SPI disable:** clearing SPE before TXC or EOT is set (RM0468 §55.4.13) isn't reported. The driver does so when it gives up a transfer.
- **USART data:** a write to TDR with the FIFO full isn't reported by the model. The FIFO is in `test_stm32_usart_driver.cpp`, which checks it.
- **USART close:** a write that clears UE may change the protected bits too. RM0468 doesn't say, and the driver closes that way.
- Interrupts, caches, the bus matrix, analog behavior, and any rule of the manuals that the table above doesn't list.
