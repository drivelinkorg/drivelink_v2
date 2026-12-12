# STM32 core_os

The H723 uses the shared FreeRTOS task and synchronization code. The
single-core task hook accepts core 0 and no affinity. Stacks are specified
in bytes in shared code and converted to FreeRTOS words at the platform
boundary. The H723 app links malloc and free to the FreeRTOS heap in AXI
SRAM, providing a single budget for Link buffers and task stacks.

TIM5 provides a 1 MHz timebase and deadline alarm without using board pins.
The interrupt extends the 32-bit counter. Readers include any pending wrap.
Service updates at least once per counter turn (about 72 minutes).
`clockDiagnostics()` reports wrap count and maximum overflow and alarm ISR
latency in microseconds. DWT remains enabled for fine measurements.

The 32 timer slots serve periodic tasks and callback timers. Task timers
notify from TIM5's interrupt and count coalesced periods. Callback timers run
on one service task. Keep callbacks short. Cancellation fences an in-flight
callback for a caller outside the service task.

KV mounts littlefs over the board's OCTOSPI1 NOR partition. Flash calls
belong on setup or configuration paths. The loader starts IWDG1, and the
app's watchdog task feeds it every 100 ms while supervised tasks make
progress. The supervisor records the first expired participant and lets
IWDG reset the board. KV initialization allows a five-second startup
deadline covering a full blank scan and initial metadata erases. Storage
errors keep USB and DFU recovery available.
