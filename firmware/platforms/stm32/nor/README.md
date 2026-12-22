# STM32 external NOR

`W25q64`, the W25Q64 SPI command layer of the H723's loader and app, and the
`Partition` that limits a caller to one region. It supports Winbond FV, JV and
JV-DTR in SDR mode, and the Puya PY25Q64HA replacement that WeAct documents.

| Header | Holds |
|---|---|
| [`w25q64.hpp`](include/stm32_nor/w25q64.hpp) | The `NorFlash` and `Transport` interfaces, `Result`, `W25q64` |
| [`partition.hpp`](include/stm32_nor/partition.hpp) | `Partition`: addresses relative to one sector-aligned region, bounds checked |
| [`error_code.hpp`](include/stm32_nor/error_code.hpp) | `errorCode()`: a failed operation as one storage error ([KV errors](../core_os/README.md#kv-store)) |

`Transport` gives complete transactions with a timeout, a monotonic microsecond
clock and a minimum-delay hook. The H7's is [`octospi/`](../octospi/README.md).

## Operations

- **Probe first.** `probe()` comes before the first access. It waits for a
  previous sector erase to finish, checks the JEDEC ID and verifies the volatile
  quad-enable setting.
- **Failures need a new probe.** After a transport or verification failure,
  the layer refuses access until `probe()` succeeds again.
- **Program** splits at page boundaries, verifies write enable and reads back
  each page. A page chunk that already matches is a no-op. A changed chunk needs
  erased locations, as Winbond specifies for quad programming. A multi-page
  write can change earlier pages before a later page fails.
- **Erase** verifies the whole 4 KiB sector.
- **Puya:** completion also checks EP_FAIL in the upper status byte. An old
  EP_FAIL doesn't stop a probe.
- **Late polls.** A status poll that finds the operation finished succeeds even
  after the timeout, so a task preempted while polling doesn't report a finished
  program or erase as failed.
- **Before a format,** `verifyIdentity()` checks identity, WIP, WEL and QE again
  after the blank scan.
- `readSingle()` verifies data without the quad data lanes.

## Constraints

- The board must have a valid supply before initialization. The layer waits 5 ms
  before the first flash access for cold-start timing.
- Page programming polls faster than a tick. During a sector erase the delay
  hook may yield: the app's does, and the loader polls its clock.
- Callers serialize access and stay in their assigned region. The command layer
  checks only the physical flash bounds. The H723's regions are in
  [memory_map.json](../../../targets/stm32h723/memory_map.json).
- Run flash operations on a setup or configuration path.

## Tests

`firmware/test/native/tests/test_stm32_nor.cpp`, on a simulated flash.
