# Aux F411 bootloader

The pure part of the STM32F411 aux's bootloader (aux_controller/D-25 to
aux_controller/D-33). It starts the installed app, or holds and lets DriveLink
install a new one over the aux link
([Bootloader and updates](../../docs/protocol/aux-link.md#bootloader-and-updates)).

- C++20, namespace `drivelink::aux_bootloader`, CMake target
  `drivelink_aux_bootloader` (on `drivelink::aux_common` and
  `drivelink::fw_update`), under the [aux rules](../CLAUDE.md): no platform
  header, allocation, clocks or logging; time comes in as a `TimeUs`; every call
  is bounded.
- The F411 target builds it into two bare-metal images, `boot_spi` and
  `boot_i2c`, which run from SRAM and serve the link from a polling loop. The
  start-up, the window, the launch and the handoff the app prints are in the
  [F411 target README](../targets/stm32f411/README.md#the-bootloader).

## Source map

| Header | Holds |
|---|---|
| [`shared_block.hpp`](include/drivelink/aux_bootloader/shared_block.hpp) | The words the app and the bootloader exchange across a reset |
| [`boot_decision.hpp`](include/drivelink/aux_bootloader/boot_decision.hpp) | `startBoot()`, the hold reasons |
| [`record.hpp`](include/drivelink/aux_bootloader/record.hpp) | The installed-image records |
| [`updater.hpp`](include/drivelink/aux_bootloader/updater.hpp) | `Updater`, `checkImage()` |

## Flash (aux_controller/D-25)

| Region | F411 sectors | Address | Size |
|---|---|---|---|
| Bootloader | 0-1 | `0x08000000` | 32 KB |
| Record | 2 | `0x08008000` | 16 KB |
| App | 3-7 | `0x0800C000` | 464 KB |

## Shared block

64 bytes at the top of SRAM that neither image initializes.

- **Request:** the app's `BootloaderEntry` writes `Enter`; the bootloader writes
  `Launch` before the reset that starts the app. A request counts only with its
  check word, once.
- **Handoff:** the bootloader leaves the app the boot's RCC_CSR, the window and
  install flags and the SHA-256 check time, with a CRC-32.
- The app's session words (aux_controller/D-13) live there too.

## Boot decision

`startBoot()` takes the request, and reads and clears the reset flags at every
boot, a `Launch` one too, so the reset that starts the app doesn't hide a later
NRST pulse (aux_controller/D-31).

1. A `Launch` request starts the app.
2. An `Enter` request holds (`Requested`).
3. Otherwise the bootloader checks the record and the image, and opens the 200 ms
   reset window (aux_controller/D-26) only after a pin reset alone.

The image check holds:

| Hold | Reason |
|---|---|
| `NoRecord` | No valid record |
| `Interrupted` | An update began |
| `BadImage` | The SHA-256 differs, or the vector table can't be started (aux_controller/D-33) |

## Record

48-byte records are appended in sector 2; the newest valid one wins.

- An update appends an invalidating record before its first erase. The record
  that names the image goes in only after its SHA-256, app descriptor and vector
  table check out.
- A full sector is erased before the next record; one that still doesn't read
  erased ends the update in `Flash`.

## Updater

`Updater` is the program handler `LinkSlave` calls in the bootloader.

- It answers every request at once and runs the flash work in slices from
  `poll()` (an erase is started, then polled; 128 bytes programmed or 1 KB hashed
  per call), so the link is served through a sector erase.
- `checkImage()` is the boot's image check: the whole image's SHA-256 and its
  vector table, once per boot.

## Power loss

An update cut short at any point leaves either the old image with its record or no
valid record. The next boot then holds (`Interrupted`, or `NoRecord` when the
record sector's erase was cut), and a new UPDATE_BEGIN starts over. The image
check at every boot means a record never starts an image it doesn't match.

The bootloader never writes its own sectors. A lost one comes back through the
ROM bootloader ([Recovery](../../docs/protocol/aux-update.md#recovery)), which
leaves the record and the app alone.

## Tests

In [`../test/native/`](../test/native/) (the `aux-native` check):
`test_bootloader.cpp`, and the end-to-end update in `test_link_slave.cpp`. They
cut power after every request, every poll and every programmed word of a whole
update.
