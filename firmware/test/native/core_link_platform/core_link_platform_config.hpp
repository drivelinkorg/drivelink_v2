#pragma once

// The native tests' CoreLink build settings (multi_controller/D-118): the
// production core_link.cpp runs on the native Link and core_os, so a test
// drives the real RX callbacks and command queue.

#include <cstddef>
#include <cstdint>

#include "drivelink/protocol/framing.hpp"

namespace core::platform {

inline constexpr size_t kMaxPayload = drivelink::protocol::kMaxPayload;
inline constexpr size_t kCommandQueueDepth = 8;
inline constexpr uint32_t kCommandTaskStack = 6144;
inline constexpr uint8_t kCommandTaskPriority = 5;
inline constexpr bool kCommandTaskSupervised = false;
inline constexpr bool kBenchCrash = false;

} // namespace core::platform
