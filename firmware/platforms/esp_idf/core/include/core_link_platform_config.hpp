#pragma once

// The S3's CoreLink build settings, from Kconfig (multi_controller/D-118).

#include <cstddef>
#include <cstdint>

#include "sdkconfig.h"

namespace core::platform {

inline constexpr size_t kMaxPayload = CONFIG_UART_COMM_MAX_PAYLOAD;
inline constexpr size_t kCommandQueueDepth = CONFIG_CORE_COMMAND_QUEUE_DEPTH;
inline constexpr uint32_t kCommandTaskStack = CONFIG_CORE_COMMAND_TASK_STACK;
inline constexpr uint8_t kCommandTaskPriority = CONFIG_CORE_COMMAND_TASK_PRIO;
inline constexpr bool kCommandTaskSupervised = true; // the S3 backend ignores it
#ifdef CONFIG_CORE_BENCH_CRASH
inline constexpr bool kBenchCrash = true;
#else
inline constexpr bool kBenchCrash = false;
#endif

} // namespace core::platform
