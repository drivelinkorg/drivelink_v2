#pragma once

// vdev's settings for the device's CoreLink (core_link_platform.hpp); the same as the boards' where they
// change what a host sees.

#include <cstddef>
#include <cstdint>

#include "drivelink/protocol/framing.hpp"

namespace core::platform
{

inline constexpr size_t kMaxPayload = drivelink::protocol::kMaxPayload;
inline constexpr size_t kCommandQueueDepth = 8;
inline constexpr uint32_t kCommandTaskStack = 6144;
inline constexpr uint8_t kCommandTaskPriority = 5;
inline constexpr bool kCommandTaskSupervised = false;
/// --allow-crash. A build setting on a board; CoreLink reads it when it starts.
inline bool kBenchCrash = false;

} // namespace core::platform
