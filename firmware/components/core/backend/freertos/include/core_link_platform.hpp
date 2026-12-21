#pragma once

// What the shared FreeRTOS CoreLink (core_link.cpp) needs from its platform
// (multi_controller/D-118). Each platform implements these functions and supplies
// `core_link_platform_config.hpp` with its build settings:
//
//   namespace core::platform {
//   inline constexpr size_t kMaxPayload;          // the link's frame payload
//   inline constexpr size_t kCommandQueueDepth;   // queued core commands
//   inline constexpr uint32_t kCommandTaskStack;  // core_cfg stack, bytes
//   inline constexpr uint8_t kCommandTaskPriority;
//   inline constexpr bool kCommandTaskSupervised; // watchdog-supervised core_cfg
//   inline constexpr bool kBenchCrash;            // BenchCrash/BenchStall build
//   }

#include <array>
#include <cstdint>

namespace core::platform {

/// The bench crash command, after its reply left. Never returns.
[[noreturn]] void benchCrash();

/// Arrange for the next reboot to enter the ROM loader (core_os::reboot()
/// follows).
void prepareRebootToLoader();

/// CPU load in percent per core at `now_us`, 255 where unavailable. Called
/// only from the core_cfg task.
std::array<uint8_t, 2> sampleCpuLoad(int64_t now_us);

} // namespace core::platform
