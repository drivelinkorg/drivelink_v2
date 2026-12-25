# Aux test support (`drivelink_aux_test_support`)

Test-only C++20 static library shared by [`../native/`](../native/) and
`firmware/test/native/`. It keeps [`../../common/`](../../common/) strictly
embedded-only: no heap allocation or fault-injection harnesses there.

| Header | Purpose |
|---|---|
| [`fake_bus.hpp`](include/aux_test/fake_bus.hpp) | `FakeBus`: an SPI and an I2C bus with a simulated `TimeUs` clock and one-shot or persistent fault injection |
| [`fake_hal.hpp`](include/aux_test/fake_hal.hpp) | `FakeHal`: `Hal` fake that logs every channel open/write/close and driver-enable call in order, injects open failures, holds simulated encoder counts and strap levels, and keeps each pin's drive level (`drives`) |
| [`fake_seams.hpp`](include/aux_test/fake_seams.hpp) | `FakeSeams` and `FakeBoardIo` (library `drivelink_aux_seam_fakes`, which defines the seams' free functions): fake `mod_motor::hw` and `mod_servo::hw` backends and a fake `BoardIo` for the runtime's `SeamHal`. They log every open, write, force, destruction and pin release in one order, with injected open, write and read errors and a settable servo resolution |
| [`link_master.hpp`](include/aux_test/link_master.hpp) | `LinkMaster`: the master end of the aux link for tests (HELLO, CONFIGURE, START, sequence numbers and mailbox transfers). A test derives from it and implements `run()`, which delivers one command to its slave or bus |
| [`test_boards.hpp`](include/aux_test/test_boards.hpp) | `stmBoard()` (fixed-timer SPI board) and `espBoard()` (pooled I2C board with two address straps), plus channel-record helpers |

`FakeBus` models:

- **SPI full-duplex:** MISO clocks the reply storage up to `rx_capacity`, which
  LinkSlave keeps zero past the reply, then zeros.
- **I2C write-then-read:** 0xFF filler past the reply, NACK, partial read with
  byte-0 reset, write-only exchanges, multi-slave isolation, stuck bus.
- Both cap slave RX at `rx_capacity`.
- **Not modelled:** SCL stretching, DMA alignment, a slave late to reload its
  reply.
