// What the F411 does on a fault: reset. The startup's Default_Handler (every
// fault and every interrupt nobody handles) branches here, and so do the
// FreeRTOS stack overflow and malloc failure hooks and configASSERT (udf).

#include "FreeRTOS.h"
#include "task.h"

#include "stm32_device.h"

extern "C" [[noreturn]] void auxF411Fault()
{
    NVIC_SystemReset();
}

extern "C" void vApplicationStackOverflowHook(TaskHandle_t /*task*/, char* /*name*/)
{
    auxF411Fault();
}

extern "C" void vApplicationMallocFailedHook(void)
{
    auxF411Fault();
}
