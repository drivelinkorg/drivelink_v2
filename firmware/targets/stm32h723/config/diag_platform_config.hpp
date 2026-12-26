#pragma once

// The H723's diag build sizes (multi_controller/D-118, multi_controller/D-119).

#include <cstddef>
#include <cstdint>

#include "drivelink/protocol/framing.hpp"
#include "stm32_core_os/priorities.hpp"

namespace diag::platform {

inline constexpr size_t kMaxPayload = drivelink::protocol::kMaxPayload;
inline constexpr size_t kRecordQueueDepth = 16;
inline constexpr size_t kQueryQueueDepth = 2;
inline constexpr uint32_t kTaskStack = 2288; // as on the S3 (static_analysis/D-48)
inline constexpr uint32_t kTaskPriority = stm32_core_os::priority::kDiag;

} // namespace diag::platform
