#pragma once

// The H723's CoreLink build settings (multi_controller/D-118, multi_controller/D-119).

#include <cstddef>
#include <cstdint>

#include "drivelink/protocol/framing.hpp"
#include "stm32_core_os/priorities.hpp"

namespace core::platform {

inline constexpr size_t kMaxPayload = drivelink::protocol::kMaxPayload;
inline constexpr size_t kCommandQueueDepth = 8;
inline constexpr uint32_t kCommandTaskStack = 6144;
inline constexpr uint8_t kCommandTaskPriority = stm32_core_os::priority::kConfig;
// SAVE and FACTORY_RESET erase NOR sectors for longer than any loop deadline,
// so core_cfg is not a watchdog participant (multi_controller/D-119).
inline constexpr bool kCommandTaskSupervised = false;
#if defined(DRIVELINK_H723_BENCH_CRASH)
inline constexpr bool kBenchCrash = true;
#else
inline constexpr bool kBenchCrash = false;
#endif

} // namespace core::platform
