#include "doctest.h"
#include "drivelink/planning_data.hpp"
#include "drivelink/protocol/gen/registry.hpp"

#include <cstdlib>
#include <fstream>
#include <nlohmann/json.hpp>

namespace
{
using namespace drivelink;
namespace hw = hwcaps;
namespace defs = protocol::defs;
using Json = nlohmann::json;

Json shipped()
{
    const auto *path = std::getenv("DRIVELINK_TEST_PLANNING");
    REQUIRE(path != nullptr);
    std::ifstream input(path);
    REQUIRE(input.good());
    return Json::parse(input);
}

Json &typeNamed(Json &data, std::string_view name)
{
    for (auto &type : data.at("types"))
    {
        if (type.at("name") == name) { return type; }
    }
    throw std::logic_error("missing test type");
}

void failsAt(const Json &data, std::string_view field)
{
    const auto result = parsePlanningCatalogue(data.dump());
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().path.find(field) != std::string::npos);
}
} // namespace

TEST_CASE("planning catalogue preserves typed defaults, sources and pin ownership")
{
    const auto catalogue = parsePlanningCatalogue(shipped().dump());
    REQUIRE_MESSAGE(catalogue.has_value(), (catalogue ? "" : catalogue.error().path + ": " + catalogue.error().message));
    const PlanningType *servo = nullptr;
    const PlanningType *aux = nullptr;
    for (const auto &[_, type] : catalogue->types)
    {
        if (type.config.descriptor.name == "actuator.servo_pwm") { servo = &type; }
        if (type.config.descriptor.name == "feedback.aux_quadrature") { aux = &type; }
    }
    REQUIRE(servo != nullptr);
    REQUIRE(aux != nullptr);
    REQUIRE(servo->pins.size() == 1);
    const auto &need = servo->pins[0];
    CHECK(need.function == hw::PinFunction::ServoPwm);
    CHECK(servo->remote_node_param_id == hw::kNoParamId);
    CHECK(servo->config.items.at(servo->frequency_param_id).descriptor.default_bits == 50);
    CHECK(servo->config.items.at(need.unit_param_id).descriptor.name == "unit");
    CHECK(servo->config.items.at(need.sub_unit_param_id).descriptor.name == "ledc_timer");
    CHECK(servo->config.items.at(512).descriptor.kind == ItemKind::Input);
    CHECK(aux->config.items.at(aux->remote_node_param_id).descriptor.name == "node");
    REQUIRE(aux->pins.size() == 2);
    CHECK(aux->pins[0].group == aux->pins[1].group);
    std::array<hw::PinClaimRequest, 2> claims;
    CHECK(hw::claimsFor(std::span<const PlanningPinNeed>{aux->pins}, aux->frequency_param_id,
                        [](uint16_t id) { return id; }, claims) == 2);
    CHECK(claims[0].unit == claims[1].unit);
}

TEST_CASE("planning catalogue rejects malformed or inconsistent data with a path")
{
    CHECK_FALSE(parsePlanningCatalogue("{"));
    CHECK_FALSE(parsePlanningCatalogue(R"({"version":1,"version":1})"));
    auto data = shipped();
    SUBCASE("version") { data["version"] = 2; failsAt(data, "version"); }
    SUBCASE("type ID") { data["types"][1]["id"] = data["types"][0]["id"]; failsAt(data, "types[1]"); }
    SUBCASE("item ID")
    {
        auto &items = data["types"][0]["items"];
        items[1]["id"] = items[0]["id"];
        failsAt(data, "items[1]");
    }
    SUBCASE("unit target")
    {
        typeNamed(data, "actuator.servo_pwm")["pins"][0]["unit"] = 1000;
        failsAt(data, "unit");
    }
    SUBCASE("remote node target")
    {
        typeNamed(data, "feedback.aux_quadrature")["remote_node"] = 1;
        failsAt(data, "remote_node");
    }
    SUBCASE("group")
    {
        typeNamed(data, "feedback.aux_quadrature")["pins"][1]["group"] = 0;
        failsAt(data, "pins");
    }
}

TEST_CASE("planning checks exact registry subsets and board hashes independently")
{
    // zlib over canonical records in sorted ID order with common seed 0x1234.
    auto data = shipped();
    data["common_hash"] = 0x1234;
    typeNamed(data, "system")["hash"] = 42;
    typeNamed(data, "loop")["hash"] = 77;
    const auto catalogue = parsePlanningCatalogue(data.dump());
    REQUIRE(catalogue.has_value());
    DeviceSnapshot snapshot;
    snapshot.types.emplace(defs::kLoopTypeId, catalogue->types.at(defs::kLoopTypeId).config);
    snapshot.types.emplace(defs::kSystemTypeId, catalogue->types.at(defs::kSystemTypeId).config);
    snapshot.info.descriptor_hash = 0x0efd6c06U;
    const auto &board = hw::kBoardWeactMiniStm32h723;
    snapshot.info.platform.board_id = static_cast<uint16_t>(board.id);
    snapshot.info.platform.hwcaps_hash = board.hash;
    CHECK(verifyPlanningDevice(*catalogue, snapshot).value_or(nullptr) == &board);
    SUBCASE("stale hash") { ++snapshot.info.descriptor_hash; }
    SUBCASE("unknown type") { snapshot.types[255].descriptor.name = "unknown"; }
    SUBCASE("unknown board") { snapshot.info.platform.board_id = 1234; }
    SUBCASE("wrong board hash") { ++snapshot.info.platform.hwcaps_hash; }
    SUBCASE("different declared board")
    {
        CHECK_FALSE(verifyPlanningDevice(*catalogue, snapshot, hw::BoardId::Esp32s3Devkit));
        return;
    }
    SUBCASE("unavailable snapshot") { snapshot.ready = false; }
    CHECK_FALSE(verifyPlanningDevice(*catalogue, snapshot));
}

TEST_CASE("planning resolves separate auxiliary board identities")
{
    const auto &spi = hw::kBoardEsp32s3AuxDevkitSpi;
    const auto &i2c = hw::kBoardEsp32s3AuxDevkitI2c;
    CHECK(planningBoard("esp32s3_aux_devkit_i2c") == &i2c);
    CHECK(planningBoard("unknown") == nullptr);
    const auto front = resolvePlanningAuxBoard("front", PlanningBoardIdentity{spi.id, spi.hash}, spi.id);
    const auto rear = resolvePlanningAuxBoard("rear", std::nullopt, i2c.id);
    REQUIRE(front.has_value());
    REQUIRE(rear.has_value());
    CHECK(front->board == &spi);
    CHECK(front->verified);
    CHECK(rear->board == &i2c);
    CHECK_FALSE(rear->verified);
    CHECK_FALSE(resolvePlanningAuxBoard("rear", PlanningBoardIdentity{spi.id, spi.hash}, i2c.id));
    CHECK_FALSE(resolvePlanningAuxBoard("rear", PlanningBoardIdentity{i2c.id, spi.hash}, i2c.id));
    CHECK_FALSE(resolvePlanningAuxBoard("rear", std::nullopt));
    CHECK_FALSE(resolvePlanningAuxBoard("rear", std::nullopt, hw::BoardId::Esp32s3Devkit));
}
