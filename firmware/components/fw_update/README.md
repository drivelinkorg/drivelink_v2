# Firmware update library

The pure part of an STM32 bootloader (multi_controller/D-42,
multi_controller/D-142): the boot-state journal, the image checks and the install
and rollback engine.

- The H723 sector-0 loader runs it at every boot, and the H723 app uses the
  journal to request an install and to confirm one.
- The aux F411 bootloader (aux_controller/D-30) keeps its own single-image state
  machine but builds on `SectoredFlash`, the CRC-32 and the shared descriptor
  check.
- It is pure C++20 with no platform, RTOS, HAL or allocation; it depends only on
  `protocol/` (SHA-256 and the app descriptor). Namespace `fw_update`.

The update contract is the S3's ([ota.md](../../../docs/protocol/ota.md)):
the app stages an image, the loader installs it, the new image boots once
pending confirmation, CONFIRM keeps it, and the next reset without CONFIRM
rolls back (multi_controller/D-141).

## Interface

- [`flash.hpp`](include/fw_update/flash.hpp): `AppFlash`, the internal flash
  region of the running app (sector erase, program units, ECC-aware reads,
  an overridable CRC-32), and `Store`, the external NOR (256-byte pages,
  4 KiB sectors). `StoreLayout` names the staging slot, the previous-image
  slot and the two journal sectors. `SectoredFlash` extends `AppFlash` for a
  flash whose sectors differ in size and whose erase the caller starts and
  polls (the F411's, which the aux bootloader erases between link exchanges).
- [`descriptor_check.hpp`](include/fw_update/descriptor_check.hpp): the app
  descriptor target check both loaders run: `scanDescriptor()` finds the
  one descriptor in an image's first 4 KB through an `ImageReader`, and
  `checkTarget()` also checks its MCU kind and board ID.
- [`journal.hpp`](include/fw_update/journal.hpp): `BootState` (phase,
  progress, the logical slot's generation bit, the installed, staged and
  previous images, the last result) and `Journal`, which loads the newest
  valid record and appends the next one.
- [`engine.hpp`](include/fw_update/engine.hpp): `runBoot()` does one boot's
  work and returns whether to launch, why it holds, and whether the image
  changed. The loader supplies a `Platform` (vector table check, watchdog
  kick, progress for the LED).
- [`crc32.hpp`](include/fw_update/crc32.hpp): CRC-32 as zlib computes it,
  for records and for the image check.

## Journal

- **Record.** 256 bytes, one NOR page: magic `DLBJ`, version 1, phase, progress,
  generation, trial boots, result, validity flags, a sequence number, three image
  descriptions (size, CRC-32, file SHA-256, ELF SHA-256) and a CRC-32 over the
  first 252 bytes. Result values are stored; never renumber them.
- **Sectors.** Records are appended into two 4 KiB sectors used in turn
  (multi_controller/D-145).
- **`load()`** takes the valid record with the newest sequence; a torn record
  fails its CRC and is skipped.
- **`append()`** writes the next erased slot after the newest record and reads it
  back; when the sector is full it erases the other sector and starts there, so
  the newest record survives a power cut during the erase.
- Each journal record takes the next sequence number, even after a record that
  failed its read-back.

## Engine

| Phase | At boot the loader |
|---|---|
| Idle | Checks the installed image's CRC-32 (multi_controller/D-143) and launches it. An image flashed by DFU (its descriptor's ELF hash is unknown) is adopted: its size and CRC are recorded. A failed CRC or ECC error, an installed image whose descriptor cannot be read, or an adoption that cannot read the image holds (`CorruptImage`); an erased app holds (`NoApp`). |
| InstallRequested | Checks the staged image (size, vector table, descriptor MCU kind, board and ELF hash, SHA-256). A bad image becomes Idle with `Rejected`. Otherwise it describes the running image and moves to Backup (or Program when there is nothing to back up). |
| Backup | Copies the running image to the previous slot, one 128 KB sector per record, then checks its SHA-256. A failure becomes Idle with `BackupFailed`; nothing in internal flash has changed. |
| Program | Erases and programs each internal sector from staging, one record per sector, then checks SHA-256 and records the CRC. It flips the generation bit (multi_controller/D-140), enters Trial and launches. A failure rolls back; with no backup it erases sector 0 and holds. |
| Trial | The trial image has already booted once, so this boot rolls back (multi_controller/D-141). A DFU reflash during the trial is adopted instead. With no previous image the new one is kept (`RollbackUnavailable`). |
| Rollback | Restores the previous image the same way, flips the generation bit back and launches. A failure erases sector 0, so no mix of the two images can boot, and holds (`CorruptImage`). |

**Power cuts.** Every phase but Idle is resumed at the next boot, and each sector
step is idempotent, so a power cut anywhere ends on a verified image.

- The record that starts writing internal flash (Program, Rollback) is written
  and read back before the first erase.
- In sector 0 the first program unit (the vector table's stack pointer and reset
  vector) is written last, after every other sector, so an interrupted copy never
  looks bootable even if the NOR stops answering; a torn vector unit is repaired
  by copying sector 0 again.

**Journal failures**

- When the journal cannot be read at all, the engine only checks the vector
  table.
- If the Trial record itself cannot be written, the app still reports the new
  image as unconfirmed (its slot flipped and pending) and refuses CONFIRM; the
  next boot writes Trial without touching internal flash.

**Restore.** A NOR copy is restored only when the journal shows an install or
rollback in progress (multi_controller/D-144); an app erased on purpose stays
erased.

## Rules

- `runBoot()` needs a scratch buffer of at least 256 bytes, a multiple of
  256 and of the program unit.
- The app writes only InstallRequested (after staging) and Idle with
  `Confirmed` (from Trial); the loader writes everything else.
- Keep it free of platform dependencies: the aux bootloader builds it from
  this directory.

Native tests: [`test_fw_update.cpp`](../../test/native/tests/test_fw_update.cpp),
including a power cut at every program and erase of an install and of a
rollback.
