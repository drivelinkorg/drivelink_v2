# STM32 external NOR

`W25q64` provides the W25Q64 SPI command layer for the H723 app and
loader. It supports Winbond FV, JV and JV-DTR in SDR mode, plus the
Puya PY25Q64HA replacement documented by WeAct. `Transport` supplies complete, timeout-bounded transactions, a
monotonic microsecond clock and a minimum delay hook. A running app can
yield in the hook during busy polling. The loader can use a polled clock.

Call `probe()` before the first access. It waits out a previous sector
erase, checks the JEDEC ID and verifies the volatile quad-enable setting.
Program operations split at page boundaries, verify write enable and
read back each page. A page chunk that already matches is a no-op. A changed
chunk requires erased locations, as specified for Winbond quad programming.
A multi-page write can modify earlier pages before a later page fails.
Erase verifies the entire 4 KiB sector. On Puya, completion also checks
EP_FAIL in the upper status byte. Historical EP_FAIL does not prevent probe.
Transport and verification failures require another successful probe.

The board must establish valid supply before initialization. The command
layer allows 5 ms before the first flash access to cover cold-start timing.
It uses sub-tick polling for page programming and allows the application
delay hook to yield during sector erase polling. A status poll that finds the
operation finished succeeds even when it came after the timeout, so a task
preempted while polling does not report a finished program or erase as failed. The application can gate
formatting with an identity, WIP, WEL and QE recheck after its blank scan.

Callers serialize access and restrict operations to their assigned region.
The command layer checks physical flash bounds. The H723 region layout
comes from [memory_map.json](../../../targets/stm32h723/memory_map.json).
Use the single-lane read for verification independent of quad data lanes.
Run flash operations on a setup or configuration path.
