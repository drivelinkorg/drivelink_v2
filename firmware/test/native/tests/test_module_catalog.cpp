// The targets' shared startup (code duplication X4): module_catalog's type
// list, core::startCore()'s core.InitFailed reports and core::bootSummary().

#include "doctest.h"

#include <algorithm>
#include <array>
#include <string_view>
#include <vector>

#include "core/boot.hpp"
#include "core/core.hpp"
#include "core/registry.hpp"
#include "core_os/native_diag.hpp"
#include "core_test_modules.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/types.hpp"
#include "mod_mock/modules.hpp"
#include "module_catalog/module_types.hpp"

namespace {

namespace codes = drivelink::protocol::defs::diag::codes;

constexpr core::InitErrors kErrors{.invalid_argument = -22, .invalid_state = -1};

/// startCore() reported core.InitFailed exactly once, with these arguments.
void checkInitFailed(core_os::Err err, uint32_t stage, uint32_t index)
{
    const auto reports = core_os::native::recordedReports();
    REQUIRE(core_os::native::reportCount(codes::core::kInitFailed) == 1);
    const auto it = std::ranges::find_if(reports, [](const core_os::native::RecordedReport &r) {
        return r.code.code == codes::core::kInitFailed.code && r.code.source == codes::core::kInitFailed.source;
    });
    REQUIRE(it != reports.end());
    CHECK(it->err == err);
    CHECK(it->arg0 == stage);
    CHECK(it->arg1 == index);
}

std::unique_ptr<core::Core> start(core_os::KvStore &store, std::span<const core::ModuleType *const> types)
{
    const core::CoreConfig cfg{};
    return core::startCore(core::prepareBoot(store, *cfg.board), cfg, types, kErrors);
}

} // namespace

TEST_CASE("module_catalog: the targets' 16 module types, in registration order")
{
    constexpr std::array<std::string_view, 16> names{
        "actuator.mock",          "feedback.mock",     "imu.mock",       "fusion.mock",
        "controller.cascade_pid", "actuator.pwm_dir",  "feedback.quadrature", "imu.i2c",
        "actuator.servo_pwm",     "actuator.aux_pwm_dir", "feedback.aux_quadrature", "actuator.aux_servo_pwm",
        "controller.aux_cascade_pid", "bus.spi",       "bus.i2c",        "link.aux",
    };
    REQUIRE(module_catalog::kModuleTypes.size() == names.size());
    for (size_t i = 0; i < names.size(); ++i) {
        CAPTURE(i);
        REQUIRE(module_catalog::kModuleTypes[i] != nullptr);
        CHECK(std::string_view(module_catalog::kModuleTypes[i]->desc.name) == names[i]);
        CHECK(core::descIsInTable(*module_catalog::kModuleTypes[i], drivelink::protocol::defs::kTypeTable));
    }
}

TEST_CASE("startCore: the targets' module types start a core, and the Boot summary counts it")
{
    testmod::reset();
    core_os::KvStore store;
    auto core = start(store, module_catalog::kModuleTypes);
    REQUIRE(core != nullptr);
    CHECK(core_os::native::reportCount(codes::core::kInitFailed) == 0);
    const core::BootSummary boot = core::bootSummary(core.get());
    CHECK(boot.instances_ok == core->instanceCount());
    CHECK(boot.instances_failed == 0);
    CHECK_FALSE(boot.safe_mode);
    core->stop();
}

TEST_CASE("startCore: a type outside the generated table is reported at the registry stage, with its index")
{
    testmod::reset();
    core_os::KvStore store;
    const std::array<const core::ModuleType *, 3> types{mod_mock::kTypes[0], mod_mock::kTypes[1], &testmod::kFullType};
    CHECK(start(store, types) == nullptr);
    checkInitFailed(kErrors.invalid_argument, core::kInitStageRegistry, 2);
}

TEST_CASE("startCore: a registry failure is reported at the registry stage, with the failing entry")
{
    testmod::reset();
    core_os::KvStore store;
    const std::array<const core::ModuleType *, 3> types{mod_mock::kTypes[0], mod_mock::kTypes[1], mod_mock::kTypes[0]};
    CHECK(start(store, types) == nullptr);
    checkInitFailed(kErrors.invalid_argument, core::kInitStageRegistry, 2); // the duplicate
}

// A failed Core::start() takes the same report; the native PeriodicTimer has
// no failure hook to reach it.
TEST_CASE("startCore: a failed boot is reported at the boot stage, index 0")
{
    testmod::reset();
    const core::CoreConfig cfg{};
    core::BootPlan plan; // no store: Core::boot() refuses it
    CHECK(core::startCore(std::move(plan), cfg, module_catalog::kModuleTypes, kErrors) == nullptr);
    checkInitFailed(kErrors.invalid_state, core::kInitStageBoot, 0);
}

TEST_CASE("bootSummary: no core reports zeros")
{
    const core::BootSummary boot = core::bootSummary(nullptr);
    CHECK(boot.instances_ok == 0);
    CHECK(boot.instances_failed == 0);
    CHECK_FALSE(boot.safe_mode);
}
