#pragma once

#include <array>
#include <cstdint>

#include "core/instance.hpp"

namespace mod_motor {

/// Bind a cascade PID's consecutive gain parameters and telemetry signals.
/// Each caller supplies its storage in descriptor order.
inline bool bindCascadePid(core::InstanceContext &ctx, uint16_t param, uint16_t signal,
                           const std::array<float *, 4> &gains, const std::array<float *, 5> &telemetry)
{
    for (auto *gain : gains) {
        if (!ctx.bindParam(param++, gain)) {
            return false;
        }
    }
    for (auto *value : telemetry) {
        if (!ctx.bindSignal(signal++, value)) {
            return false;
        }
    }
    return true;
}

} // namespace mod_motor
