# Cortex-M7 helpers

The parts of the H723's loader and app that touch the Cortex-M7 core itself:
MPU and caches, the jump to a vector table, fault capture, and writes to
retained SRAM4. `drivelink_stm32_cm7`, namespace `stm32_cm7`; built over the
core-neutral [`cortex_m/`](../cortex_m/README.md), which it adds itself, and
the [`boot/`](../boot/README.md) contract.

## Source map

| Header ([`include/stm32_cm7/`](include/stm32_cm7/)) | Holds |
|---|---|
| [`mpu_cache.hpp`](include/stm32_cm7/mpu_cache.hpp) | `initMpuAndCaches()`, `disableAllMpuRegions()` |
| [`rom_jump.hpp`](include/stm32_cm7/rom_jump.hpp) | `jumpToVectorTable()` |
| [`fault_handlers.hpp`](include/stm32_cm7/fault_handlers.hpp) | `configureFaultHandlers()` and the fault record |
| [`sram_retention.hpp`](include/stm32_cm7/sram_retention.hpp) | RAM section macros and the retained handoff writes |

## MPU and caches

`initMpuAndCaches(regions, count)` turns the MPU off, clears every region the
hardware has (`MPU->TYPE.DREGION`), writes the target's table, turns the MPU on
with the default map for privileged code (`PRIVDEFENA`), then enables the
I-cache and D-cache. An entry whose index the hardware lacks is skipped. The
target owns the table
([H723](../../../targets/stm32h723/README.md#mpu-map-cortex-m7)).

## Vector-table jump

`jumpToVectorTable(base)` never returns. It quiets the core, cleans and
disables the D-cache, disables the I-cache and the MPU, and branches through
the table. The loader uses it for the app and for the ROM bootloader.

## Fault record

`configureFaultHandlers(handoff, ecc_flush_word)` arms the record, links the
fault trampolines and enables the MemManage, BusFault and UsageFault handlers.

- On a fault, interrupts go off and the handler adds the crash to the last
  committed handoff record, or to an empty one if none is valid: PC, LR, PSR
  and the stack pointer before the exception, the fault status and address
  registers, and the active vector. Then it resets the MCU.
- If the exception frame could not be stacked, only the stack pointer is
  recorded.
- Before `configureFaultHandlers()`, a fault only resets.

## Retained SRAM4

The H7's SRAM keeps the last write in an ECC buffer, so a reset right after a
write can lose it.

- `writeRetainedWords()` writes whole 32-bit words, reads them back and writes
  a separate flush word, with barriers. All retained data goes through it.
- `initializeHandoffBlock()` is for a power-on or brown-out. It never reads
  SRAM4, whose ECC is not initialized yet.
- `readHandoffBlock()` is for a warm entry: the committed primary, else the
  committed backup.
- `writeHandoffBlock()` publishes with the backup
  ([order](../boot/README.md#handoff-record)). Its caller serializes ordinary
  writers. A fault handler may interrupt a publication; it starts from the last
  committed record and takes no lock.

The word after the primary record is the first flush word and the backup
marker, so `writeHandoffBlock()` flushes through the word after it. The backup
starts 32 bytes after the marker.

## Section macros

| Macro | Section | Alignment | For |
|---|---|---|---|
| `DRIVELINK_DMA_BUFFER` | `.dma_bss` | 32 | Zeroed DMA buffers in D2 SRAM |
| `DRIVELINK_DMA_DATA` | `.dma_data` | 32 | Initialized DMA data in D2 SRAM |
| `DRIVELINK_AXISRAM_BSS` | `.axisram_bss` | 8 | Large zeroed objects in AXI SRAM |
| `DRIVELINK_SRAM4_RETAINED` | `.sram4_retained` | | Data that survives a reset |
| `DRIVELINK_SRAM4_BDMA` | `.sram4_bdma` | 32 | BDMA buffers in SRAM4 |

The target's linker script places the sections.

## Tests

No native test covers this library. The pure parts it relies on (publication,
recovery, stack-pointer arithmetic) are tested with `boot/`; `fw-h723` builds
it, and the H723's `fault` bench image and the
[recovery cases](../../../../docs/bench.md) exercise it.
