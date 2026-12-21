#pragma once

// The S3's diag build sizes, from Kconfig (multi_controller/D-118).

#include <cstddef>
#include <cstdint>

#include "sdkconfig.h"

namespace diag::platform {

inline constexpr size_t kMaxPayload = CONFIG_UART_COMM_MAX_PAYLOAD;
inline constexpr size_t kRecordQueueDepth = CONFIG_DIAG_RECORD_QUEUE_DEPTH;
inline constexpr size_t kQueryQueueDepth = CONFIG_DIAG_QUERY_QUEUE_DEPTH;
inline constexpr uint32_t kTaskStack = CONFIG_DIAG_TASK_STACK;
inline constexpr uint32_t kTaskPriority = CONFIG_DIAG_TASK_PRIO;

} // namespace diag::platform
