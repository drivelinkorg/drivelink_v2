#pragma once

// The argument checks of core_os::PeriodicTask that every backend shares
// (code_duplication/D-47). Pure; each backend maps the refusal to its own
// error value and adds its own limits (STM32: the core and the priority).

#include <cstdint>

#include "core_os/types.hpp"

namespace core_os::detail {

/// Why `PeriodicTask::start()` refuses before it creates anything.
enum class PeriodicRefusal : uint8_t {
    None,
    Running,     ///< the task is already running
    BadArgument, ///< a null `fn`, or a period under the backend's minimum
};

/// `min_period_us` is the backend's shortest period (1: any nonzero period).
constexpr PeriodicRefusal checkPeriodicStart(bool running, TickFn fn, uint32_t period_us, uint32_t min_period_us = 1)
{
    if (running) {
        return PeriodicRefusal::Running;
    }
    return (fn == nullptr || period_us < min_period_us) ? PeriodicRefusal::BadArgument : PeriodicRefusal::None;
}

/// Whether `PeriodicTask::setPeriod()` takes `period_us`.
constexpr bool periodAccepted(uint32_t period_us, uint32_t min_period_us = 1)
{
    return period_us >= min_period_us;
}

} // namespace core_os::detail
