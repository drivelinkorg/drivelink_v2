// vdev's hardware models (host/vdev/README.md, "Models by board"): each rule of a model has a
// case here that fails without it. The expected values come from the drivers' sources, which the
// models name, never from a model's own output.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <algorithm>
#include <cstdint>
#include <string_view>

#include "board_models.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "module_catalog/module_types.hpp"

namespace {

namespace hw = drivelink::hwcaps;
namespace models = vdev::models;

const hw::Board &kS3 = hw::kBoardEsp32s3Devkit;
const hw::Board &kH723 = hw::kBoardWeactMiniStm32h723;

} // namespace

TEST_CASE("board: one call sets the rules, the error codes and the pins of every model")
{
    models::setBoard(kS3);
    CHECK(models::family() == models::Family::Esp32s3);
    CHECK(models::errors().invalid_arg == 0x102); // ESP_ERR_INVALID_ARG
    CHECK(models::errors().taken == 0x103);       // ESP_ERR_INVALID_STATE
    CHECK(models::outputPin(48));
    CHECK_FALSE(models::outputPin(22)); // the S3 has no GPIO 22 to 25
    CHECK_FALSE(models::inputPin(255));

    models::setBoard(kH723);
    CHECK(models::family() == models::Family::Stm32h723);
    CHECK(models::errors().invalid_arg == -22);
    CHECK(models::errors().taken == -16);
    CHECK(models::outputPin(hw::stm32Pin('E', 14)));
    CHECK_FALSE(models::outputPin(hw::stm32Pin('F', 0))); // no port F on the 100-pin package
}

TEST_CASE("board: vdev registers the targets' module types and then bus.sim")
{
    const auto &types = models::moduleTypes();
    CHECK(std::ranges::equal(module_catalog::kModuleTypes, std::span(types).first(types.size() - 1U)));
    CHECK(std::string_view(types.back()->desc.name) == "bus.sim");
}
