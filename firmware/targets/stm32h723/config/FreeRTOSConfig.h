#pragma once

// The H723 heap: AXI SRAM (app main.cpp places ucHeap there).
#define configTOTAL_HEAP_SIZE                   ((size_t)(240 * 1024)) /* multi_controller/D-120; +16 KiB for the M11 bus layout */

#include "drivelink_freertos_config.h"
