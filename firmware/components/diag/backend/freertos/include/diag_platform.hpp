#pragma once

// What the shared FreeRTOS diag backend (diag.cpp, diag_reporter.cpp) needs
// from its platform (multi_controller/D-118). Each platform implements these functions and
// supplies `diag_platform_config.hpp` with its build sizes:
//
//   namespace diag::platform {
//   inline constexpr size_t kMaxPayload;          // the link's frame payload
//   inline constexpr size_t kRecordQueueDepth;    // queued records and clears
//   inline constexpr size_t kQueryQueueDepth;     // queued diag queries
//   inline constexpr uint32_t kTaskStack;         // Reporter task stack, bytes
//   inline constexpr uint32_t kTaskPriority;      // Reporter task priority
//   }

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "drivelink/protocol/gen/registry.hpp"

namespace diag::platform {

/// Monotonic microseconds since boot. Any context.
uint64_t nowUs();

/// This boot's reset reason in the portable list of docs/protocol/diag.md.
uint8_t resetReason();

/// The running firmware's version string (at most 32 bytes are reported).
std::string_view firmwareVersion();

/// The portable category of a raw platform error code.
drivelink::protocol::defs::ErrorCategory errorCategory(int32_t raw);

} // namespace diag::platform
