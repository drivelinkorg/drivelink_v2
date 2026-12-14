# STM32H7 internal flash

`InternalFlash` is the H723 loader's `fw_update::AppFlash`: one region of
whole 128 KB sectors in bank 1 (the app, sectors 1 to 7). `geometry.hpp` is
pure C++ and holds the sector and flash-word arithmetic, tested in
`firmware/test/native/tests/test_stm32_flash.cpp`. The rest needs the chip.

## Operations

| Call | What it does |
|---|---|
| `eraseSector(i)` | Unlocks `FLASH_CR1`, clears every status flag, erases bank sector `first_sector + i` with x32 parallelism, locks again |
| `program(offset, data)` | Whole 32-byte flash words only. Each word must read erased first; it is written as eight 32-bit stores under `PG`, then read back and compared |
| `read(offset, out)` | Returns false on a double ECC error instead of faulting |
| `crc32(size, out)` | zlib CRC-32 of the region's first `size` bytes on the CRC unit, with the same value as the software CRC |
| `hardwareIwdg()` | The option bytes start `IWDG1` in hardware (`IWDG1_SW` clear) |

Erase or program sets the error result on `WRPERR`, `PGSERR`, `STRBERR`,
`INCERR` or `OPERR`. Interrupts are masked during each operation and the
D-cache lines of the range are invalidated when the cache is on.

## Sequences and where they come from

The register sequences follow RM0468 section 4 and STM32CubeH7's HAL
(`FLASH_Erase_Sector`, `HAL_FLASH_Program`, `FLASH_WaitForLastOperation`):

- Unlock: `KEYR1` = `0x45670123`, then `0xCDEF89AB`; lock with `CR1.LOCK`.
- Wait: poll `SR1.QW` until clear, then read the error bits; flags clear by
  writing the same bits to `CCR1`.
- Erase: clear `PSIZE` and `SNB`, then set `SER`, `PSIZE` = x32 (the HAL's
  `FLASH_VOLTAGE_RANGE_3`), `SNB` and `START` together; wait; clear `SER`
  and `SNB`.
- Program: wait, set `PG`, ISB and DSB, store the eight words, ISB and DSB,
  wait, clear `PG`.

## Running while the bank is busy

The erase, program and wait functions are `.ramfunc` with `long_call`: the
loader's linker script places them in ITCM and its startup copies them there
in 64-bit words. They call nothing outside ITCM, so the core keeps running
while a sector erases, and refreshes `IWDG1` in the wait loop when the
constructor's `kick_iwdg` is set (boards whose option bytes start the
watchdog in hardware). The wait loop gives up after 2^30 polls, far past
the longest sector erase at any clock the loader or app runs at, and the
erase or program then fails instead of hanging. A target that links this
library must provide the `.ramfunc` output section.

## ECC on reads

A read that meets a double ECC error (a flash word whose programming was cut
off) gets an AXI bus error. Reads run with `FAULTMASK` set and
`SCB_CCR.BFHFNMIGN`, so the precise bus fault is ignored, then check
`SR1.DBECCERR`. A failed read clears the fault status in `CFSR`. Single
(corrected) errors are cleared and ignored. This behaviour is checked on the
bench (M9a bench runs), not natively.

## CRC unit

`CRC->CR` uses the 32-bit polynomial `0x04C11DB7`, initial value
`0xFFFFFFFF`, input reversed by word and output reversed. `DR` then holds
the reflected CRC-32 register, which is `fw_update::crc32Update()`'s state
before its final XOR. Whole words go through the unit; the last 1 to 3
bytes continue in software. The first call checks the unit against the
software CRC on eight fixed bytes and falls back to the software CRC if
they differ. The CRC clock is switched off after each call.
