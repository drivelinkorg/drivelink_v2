#pragma once

#include <type_traits>

#include "core/instance.hpp"
#include "core_os/types.hpp"

namespace core {

/// Open a local motor, encoder or servo backend after binding its parameters.
/// Their InitFailed contracts use stage 1 for an unset pin or unit and
/// stage 2 for a backend error (diag_codes.yaml).
template <typename Open>
auto openLocalHardware(InstanceContext &ctx, bool configured, Open open)
{
    constexpr uint32_t kStageUnset = 1;
    constexpr uint32_t kStageBackend = 2;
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

} // namespace core
