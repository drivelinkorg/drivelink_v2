#pragma once

#include <type_traits>

#include "core/instance.hpp"
#include "core/pin_drive.hpp"
#include "core_os/types.hpp"

namespace core {

/// The stages of a local motor, encoder or servo type's InitFailed (diag_codes.yaml): an
/// unset pin or unit, and a backend error.
inline constexpr uint32_t kStageUnset = 1;
inline constexpr uint32_t kStageBackend = 2;

/// Open a local motor, encoder or servo backend after binding its parameters.
template <typename Open>
auto openLocalHardware(InstanceContext &ctx, bool configured, Open open)
{
    if (!configured) {
        ctx.fail(kStageUnset, -1);
        return std::invoke_result_t<Open &, core_os::Err &>{};
    }
    core_os::Err err = core_os::kOk;
    auto backend = open(err);
    if (!backend) {
        ctx.fail(kStageBackend, err != core_os::kOk ? err : -1);
    }
    return backend;
}

/// `openLocalHardware()` for a backend with output pins: then set their drive. The backend
/// opens its outputs off, so no edge runs at the driver's own level.
template <size_t N, typename Open>
auto openLocalOutput(InstanceContext &ctx, bool configured, const PinDrives<N> &drives, Open open)
{
    auto backend = openLocalHardware(ctx, configured, open);
    if (backend) {
        if (const core_os::Err err = drives.apply(); err != core_os::kOk) {
            ctx.fail(kStageBackend, err);
            backend.reset();
        }
    }
    return backend;
}

} // namespace core
