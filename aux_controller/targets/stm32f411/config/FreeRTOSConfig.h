#pragma once

// The F411 heap, in SRAM1 .bss (main.cpp's ucHeap): the task stacks and the
// C++ allocations (malloc and free wrap to it).
#define configTOTAL_HEAP_SIZE                   ((size_t)(48 * 1024))

#include "drivelink_freertos_config.h"
