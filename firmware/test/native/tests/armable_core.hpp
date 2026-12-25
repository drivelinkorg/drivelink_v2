#pragma once

// Boots a core that ARM accepts: a command group must have an input, here
// the duty of actuator.mock instance 0 on loop 1.

#include <span>
#include <vector>

#include "core/core.hpp"
#include "core/persistence.hpp"
#include "doctest.h"
#include "drivelink/hwcaps/registry.hpp"
#include "drivelink/protocol/gen/type_actuator_mock.hpp"
#include "module_test_support.hpp"

namespace armable_core {

inline void start(core::Core &c, core_os::KvStore &store, std::span<const core::ModuleType *const> types,
                  const std::vector<core::persist::StoredInstance> &layout)
{
    namespace duty = drivelink::protocol::defs::actuator_mock;
    module_test::boot(c, store, types, layout);
    const core::Ref input{duty::kTypeId, 0, duty::kDuty};
    module_test::commandGroup(c, {&input, 1}, 0, 1);
    REQUIRE(c.start().ok());
}

} // namespace armable_core
