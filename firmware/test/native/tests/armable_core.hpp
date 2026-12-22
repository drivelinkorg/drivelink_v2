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

namespace armable_core {

inline void start(core::Core &c, core_os::KvStore &store, std::span<const core::ModuleType *const> types,
                  const std::vector<core::persist::StoredInstance> &layout)
{
    namespace duty = drivelink::protocol::defs::actuator_mock;
    REQUIRE(core::persist::saveConfig(store, 1, layout, {}).ok());
    REQUIRE(c.init(types).ok());
    REQUIRE(c.boot(core::prepareBoot(store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
    const core::Ref input{duty::kTypeId, 0, duty::kDuty};
    REQUIRE(c.groups().stageConfig(core::GroupKind::Command, 0, 1, 1, {&input, 1}).ok());
    c.loop(1).runTick(1);
    REQUIRE(c.groups().complete(core::GroupKind::Command, 0, 0).ok());
    REQUIRE(c.start().ok());
}

} // namespace armable_core
