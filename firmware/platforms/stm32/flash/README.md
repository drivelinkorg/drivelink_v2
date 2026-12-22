# STM32 internal flash

Erase, program and read of the MCU's own flash, for the two loaders.
`DRIVELINK_STM32_FAMILY` picks the driver:

| Family | Class | Used as | Range |
|---|---|---|---|
| H7 | `InternalFlash` | The H723 loader's `fw_update::AppFlash` | Whole 128 KB sectors in bank 1: the app, sectors 1 to 7 |
| F4 | `f4::F4Flash` | The aux F411 bootloader's `fw_update::SectoredFlash` | Sectors of different sizes: its app region, sectors 3 to 7, or its record sector 2 |

[`geometry.hpp`](include/stm32_flash/geometry.hpp) (H7 sectors and flash words)
and [`f4_geometry.hpp`](include/stm32_flash/f4_geometry.hpp) are pure C++.
The two update engines are in
[fw_update](../../../components/fw_update/README.md).

## H7

| Call | What it does |
|---|---|
| `eraseSector(i)` | Unlocks `FLASH_CR1`, clears every status flag, erases bank sector `first_sector + i` with x32 parallelism, locks again |
| `program(offset, data)` | Whole 32-byte flash words only. Each word must read erased first; it is written as eight 32-bit stores under `PG`, then read back and compared |
| `read(offset, out)` | Returns false on a double ECC error instead of faulting |
| `crc32(size, out)` | zlib CRC-32 of the region's first `size` bytes on the CRC unit, with the same value as the software CRC |
| `hardwareIwdg()` | The option bytes start `IWDG1` in hardware (`IWDG1_SW` clear) |

- An erase or program fails on `WRPERR`, `PGSERR`, `STRBERR`, `INCERR` or
  `OPERR`.
- Interrupts are masked during each operation. The D-cache lines of the range
  are invalidated when the cache is on.

### Sequences

From RM0468 section 4 and STM32CubeH7's HAL (`FLASH_Erase_Sector`,
`HAL_FLASH_Program`, `FLASH_WaitForLastOperation`):

- **Unlock:** `KEYR1` = `0x45670123`, then `0xCDEF89AB`; lock with `CR1.LOCK`.
- **Wait:** poll `SR1.QW` until clear, then read the error bits. Flags clear by
  writing the same bits to `CCR1`.
- **Erase:** clear `PSIZE` and `SNB`, then set `SER`, `PSIZE` = x32 (the HAL's
  `FLASH_VOLTAGE_RANGE_3`), `SNB` and `START` together; wait; clear `SER` and
  `SNB`.
- **Program:** wait, set `PG`, ISB and DSB, store the eight words, ISB and DSB,
  wait, clear `PG`.

### Running while the bank is busy

- The erase, program and wait functions are `.ramfunc` with `long_call`. The
  loader's linker script places them in ITCM, and its startup copies them there
  in 64-bit words. A target that links this library must provide the
  `.ramfunc` output section.
- They call nothing outside ITCM, so the core keeps running while a sector
  erases.
- With the constructor's `kick_iwdg`, the wait loop refreshes `IWDG1`. It is
  for boards whose option bytes start the watchdog in hardware.
- The wait gives up after 2^30 polls, far past the longest sector erase at any
  clock the loader or app runs at. The erase or program then fails instead of
  hanging.

### ECC on reads

A flash word whose programming was cut off gives a double ECC error, and the
read gets an AXI bus error.

- Reads run with `FAULTMASK` set and `SCB_CCR.BFHFNMIGN`, so the precise bus
  fault is ignored, then check `SR1.DBECCERR`.
- A failed read clears the fault status in `CFSR`. Single, corrected errors are
  cleared and ignored.

### CRC unit

- `CRC->CR` uses the 32-bit polynomial `0x04C11DB7`, initial value
  `0xFFFFFFFF`, input reversed by word and output reversed. `DR` then holds the
  reflected CRC-32 register, which is `fw_update::crc32Update()`'s state before
  its final XOR.
- Whole words go through the unit; the last 1 to 3 bytes continue in software.
- The first call checks the unit against the software CRC on eight fixed bytes
  and falls back to software if they differ.
- The CRC clock is switched off after each call.

## F4

`f4_geometry.hpp` holds the STM32F411's sector map (RM0383 Rev 4 Table 4:
4 x 16 KB, 64 KB, 3 x 128 KB from `0x08000000`), a `Range` of whole sectors,
the sector of an offset, the sectors an image's size needs, and word alignment
(x32, Table 6).

| Call | What it does |
|---|---|
| `startErase(i)` | Refuses while busy, unlocks `FLASH_CR`, clears the error flags, sets `PSIZE` x32, `SER` and `SNB` = `first + i`, then `STRT`, and returns at once |
| `pollErase()` | `Busy` while `FLASH_SR.BSY` (reloading the IWDG with `kick_iwdg`); then clears `SER` and `SNB`, locks, flushes the ART caches and reports once `Done`, or `Failed` with the error bits in `errorFlags()` |
| `program(offset, data)` | Whole words only. Each word must read erased; `PG` with `PSIZE` x32, one 32-bit store, wait for `BSY`, clear `PG`, then read back |
| `read(offset, out)` | A copy from the memory map; the F4 has no flash ECC to catch |
| `hardwareIwdg()` | The option bytes start the IWDG at reset (`FLASH_OPTCR.WDG_SW` clear) |

- **Run from SRAM.** A read or a fetch from the flash while it erases or
  programs stalls the bus (RM0383 §3.5). The bootloader therefore runs from
  SRAM with its vector table there, and keeps serving the link through an
  erase. The program and wait loops are `.ramfunc`.
- **Bounded waits.** A program wait gives up after 2^28 polls, reported as bit
  31 of `errorFlags()`. A word that reads back wrong sets bit 30. `pollErase()`
  has no limit of its own.
- **Sources** (RM0383 Rev 4): the unlock keys `0x45670123` then `0xCDEF89AB`,
  where a wrong sequence locks `FLASH_CR` until reset (§3.5.1); the sector
  erase and program sequences (§3.5.3, §3.5.4); `PGSERR`, `PGPERR`, `PGAERR`,
  `WRPERR` and `OPERR` clear by writing 1 (§3.8.4); the I and D caches are
  flushed while they are off, after an erase (§3.5.4, "Programming and caches").
- **Times** (DS10314 Rev 8 Table 45): a word takes 16 µs (100 µs max); a 16, 64
  or 128 KB sector takes 0.25, 0.55 or 1 s, twice that at most.

## Tests

`firmware/test/native/tests/test_stm32_flash.cpp` tests both geometry headers.
The drivers need the chip: the ECC behaviour and the erase and program paths
are checked on the [bench](../../../../docs/bench.md), not natively.
