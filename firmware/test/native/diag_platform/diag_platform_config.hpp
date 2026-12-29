#pragma once

// The build sizes of the device's diagnostics in diag_reporter_tests, as on both boards.

#include <cstddef>
#include <cstdint>

#include "drivelink/protocol/framing.hpp"

namespace diag::platform {

inline constexpr size_t kMaxPayload = drivelink::protocol::kMaxPayload;
inline constexpr size_t kRecordQueueDepth = 16;
inline constexpr size_t kQueryQueueDepth = 2;
inline constexpr uint32_t kTaskStack = 2288;
inline constexpr uint32_t kTaskPriority = 5;

} // namespace diag::platform
