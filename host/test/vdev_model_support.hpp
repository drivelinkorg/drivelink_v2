#pragma once

// What the tests of vdev's hardware models share: the boards, their drivers' error codes, and the
// cases that test one rule of model_rules.hpp.
#include <optional>
#include <set>
#include <string_view>

#include "board_models.hpp"
#include "core_os/types.hpp"
#include "doctest.h"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "motor_axes.hpp"
#include "motor_plant.hpp"

namespace vdev_model_test {

namespace hw = drivelink::hwcaps;
namespace models = vdev::models;

inline const hw::Board &kS3 = hw::kBoardEsp32s3Devkit;
inline const hw::Board &kH723 = hw::kBoardWeactMiniStm32h723;

// ESP-IDF's codes and the STM32 drivers' errno values, written out: a model's own table is not
// what it is compared with.
inline constexpr core_os::Err kEspInvalidArg = 0x102;
inline constexpr core_os::Err kEspInvalidState = 0x103;
inline constexpr core_os::Err kEinval = -22;
inline constexpr core_os::Err kEbusy = -16;

/// The rules that a case tests: each RULE_CASE adds its id when the program starts.
inline std::set<std::string_view> &testedRules()
{
    static std::set<std::string_view> ids;
    return ids;
}

// A test of the rule `id` of model_rules.hpp.
#define RULE_CASE(id) RULE_CASE_AT(id, __LINE__)
#define RULE_CASE_AT(id, line) RULE_CASE_LINE(id, line)
#define RULE_CASE_LINE(id, line)                                                                                       \
    static const bool g_rule_##line = vdev_model_test::testedRules().insert(id).second;                                \
    TEST_CASE("rule " id)

/// A board that has just started.
inline void start(const hw::Board &board)
{
    models::setBoard(board);
    models::newBoot();
    (void)models::attachMotor(std::nullopt, true);
    (void)models::setEncoderNoise(0, 0);
}

} // namespace vdev_model_test
