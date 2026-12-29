#pragma once

// vdev's settings for the device's diagnostics (diag_platform.hpp); the queues and the payload as on both
// boards, because a host sees what gets lost.

#include <cstddef>
#include <cstdint>

#include "drivelink/protocol/framing.hpp"

namespace diag::platform
{

inline constexpr size_t kMaxPayload = drivelink::protocol::kMaxPayload;
inline constexpr size_t kRecordQueueDepth = 16;
inline constexpr size_t kQueryQueueDepth = 2;
inline constexpr uint32_t kTaskStack = 2288;
inline constexpr uint32_t kTaskPriority = 5;

} // namespace diag::platform
