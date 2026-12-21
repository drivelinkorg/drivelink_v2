# STM32 core_os

The H723 uses the shared FreeRTOS task and synchronization code. The
single-core task hook accepts core 0 and no affinity. Stacks are specified
in bytes in shared code and converted to FreeRTOS words at the platform
boundary. The H723 app links malloc and free to the FreeRTOS heap in AXI
SRAM, providing a single budget for Link buffers and task stacks; the F411
skeleton links `memory.cpp` the same way. `src/syscalls.cpp` (the newlib
stubs) is built into every STM32 executable: the H723 loader and app and the
F411 app.

TIM5 provides a 1 MHz timebase and deadline alarm without using board pins.
The interrupt extends the 32-bit counter. Readers include any pending wrap.
Service updates at least once per counter turn (about 72 minutes).
`clockDiagnostics()` reports wrap count and maximum overflow and alarm ISR
latency in microseconds. DWT remains enabled for fine measurements.
`clock.cpp` and `timer_service.cpp` are shared by the STM32 families; the
DWT unlock (H7 only) and TIM5's RCC clock enable come from
`src/family/<family>/core_os_family.hpp`, which the target puts on the
include path for `DRIVELINK_STM32_FAMILY`.

The 32 timer slots serve periodic tasks and callback timers. Task timers
notify from TIM5's interrupt and count coalesced periods. Callback timers run
on one service task. Keep callbacks short. The minimum periodic interval is
500 us. An overdue burst cannot continually repend TIM5 from within its IRQ.
The handler allows at least 50 us before the next compare in that case and
preserves the queued absolute deadlines and elapsed counts. Timer state uses
the syscall-priority mask. The clock's brief wrap and register snapshots use
PRIMASK.

Cancellation fences an in-flight callback for a caller outside the service
task, even after the callback has cancelled itself. A self-cancelled timer
can start again once its retiring callback exits. The deadline query reports
the latest nonzero elapsed count consumed by the calling task or the deadline
of the currently executing service callback.

KV mounts littlefs over the board's OCTOSPI1 NOR partition. Flash calls
belong on setup or configuration paths. A KV call that fails after a NOR
operation failed returns that operation's `stm32_nor::errorCode()`,
`-(100 + 16 * operation + result)` with operation 0 probe, 1 read,
2 program, 3 erase and 4 verify and the `stm32_nor::Result` value, in place
of littlefs's `LFS_ERR_IO`. These lie below littlefs's errors, map to the
`io` error category, and reach the host as the `esp_err` of
`core.NvsWriteFailed` and `core.NvsInitFailed`. After one, littlefs refuses
further I/O until the next remount (a reboot), so later calls return
`LFS_ERR_IO` (-5) without touching the NOR (issue 319). The loader starts IWDG1, and the
app's watchdog task feeds it (`stm32_iwdg::feed()`, `iwdg/`) every 100 ms while supervised tasks make
progress. It validates TIM5 advancement against the independent FreeRTOS tick.
Expiration is terminal until reset, including when a participant unregisters
after its deadline but before the next supervision pass. Startup can publish
health only through the supervisor. Period changes permit one watchdog transition
interval per completed callback. Repeated USB restarts receive progress credit
for at most 500 ms until service has stayed stable for 100 ms.

Task priorities come from `stm32_core_os/priorities.hpp` (multi_controller/D-119): the
supervisor 31, the timer service 30, USB 26, Link RX and TX 25, loops 1..20
(their `priority` param, one to one), `core_cfg` 4, diag 3 and main 2.
`PeriodicTask` refuses anything outside 1..20. A periodic task is a watchdog
participant unless `setSupervised(false)` came first: `core_cfg` is not
one, because SAVE and FACTORY_RESET erase NOR sectors for longer than a
loop deadline. When several participants expire together the first in
registration order is named.

`core_os_stm32.cpp` is the rest of the core_os contract. The target calls
`configure()` from `main()` before the scheduler, with:
- the safe-mode crash counter: three words and an ECC flush word in SRAM4
  after the handoff backup, valid only with their magic and complement, so
  a power-on reads 0;
- this boot's report from the loader's handoff (`crash_report.hpp`): the
  reset reason in the portable list (RCC_RSR, the named-watchdog flag and
  the fault record, in that order) and the crash record, served only on
  the boot after the crash;
- the version, the capture ring (its own AXI SRAM region, outside the
  heap) and the reboot path through the loader.

The diag sink forwards to the shared diag backend. `GET_TASK_STATS` reports
the eight fixed tasks by name (main, Link RX and TX, diag, timer service,
`core_cfg`, USB and the supervisor) and the FreeRTOS heap's free, minimum
and largest block (multi_controller/D-123). The idle task's run-time counter on TIM5's microseconds gives the
CPU load in STATUS.

`ota_stm32.cpp` is the app's OTA backend over `fw_update::AppUpdate`
(M9a). `kv_store_stm32.cpp` owns the NOR and lends it, under the KV mutex,
as a `fw_update::Store` limited to the `staging` and `boot_state`
partitions (`withUpdateStore()`). Like the loader's store, it probes the
NOR again and repeats an operation once after a transport or verify failure,
so one late poll does not fail an upload. BEGIN and WRITE fill the staging slot,
erasing 4 KiB sectors as writes advance; FINISH reads the bytes back and
checks their SHA-256 and app descriptor; select journals an install request
that the loader carries out at the next reset; CONFIRM journals the running
trial as confirmed. STATUS reports capacity 917,504, the logical running and
boot slots from the journal's generation bit, and pending confirmation.
`otaImageUnconfirmed()` reads the journal and answers true when it cannot.
When the NOR has never answered a probe since boot, `info()` reports
capacity 0 (multi_controller/D-121) so ARM is not gated. Once it has answered, a NOR or
journal failure is returned as an error (`Io`), because the update state is
then unknown.

Main gives KV 3.5 s for mount, the full blank scan and format after the flash
probe. At 30 MHz the scan takes roughly 350 ms on the wire before command
overhead, and initial metadata erases have up to 400 ms each on Winbond.
The budget checks gate starting further operations. Main has a five-second
supervision interval during initialization. Storage errors keep USB and DFU
recovery available. Runtime statistics record stack high-water marks for
main, watchdog, timer service, Link, USB and idle.
