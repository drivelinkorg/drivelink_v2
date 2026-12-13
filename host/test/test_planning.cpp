#include "doctest.h"
#include "drivelink/allocation.hpp"
#include "drivelink/planning_data.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/gen/type_actuator_pwm_dir.hpp"
#include "drivelink/protocol/gen/type_system.hpp"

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

ConfigValue integer(uint64_t value) { return {value, {}}; }
ConfigValue textValue(std::string value) { return {std::move(value), {}}; }

DeviceConfig fullConfig()
{
    DeviceConfig config;
    config.version = 1;
    config.loops.emplace().try_emplace("control");
    config.instances.emplace();
    return config;
}

InstanceConfig motor(ConfigValue pwm, ConfigValue direction, ConfigValue unit)
{
    return {"actuator.pwm_dir", "control", {
        {"pwm_pin", std::move(pwm)}, {"dir_pin", std::move(direction)}, {"unit", std::move(unit)},
    }};
}

uint64_t valueOf(const DeviceConfig &config, const std::string &label, const std::string &name)
{
    return std::get<uint64_t>(config.instances->at(label).params.at(name).value);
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
    CHECK(catalogue->has_pin_requirements);
    const auto &need = servo->pins[0];
    CHECK(need.function == hw::PinFunction::ServoPwm);
    CHECK(need.required);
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
    SUBCASE("version") { data["version"] = 3; failsAt(data, "version"); }
    SUBCASE("required pin")
    {
        typeNamed(data, "actuator.servo_pwm")["pins"][0].erase("required");
        failsAt(data, "required");
    }
    SUBCASE("conditional slot")
    {
        typeNamed(data, "actuator.servo_pwm")["pins"][0]["spi_slot"] = 0;
        failsAt(data, "spi_slot");
    }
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

TEST_CASE("planning catalogue v1 remains readable for metadata")
{
    auto data = shipped();
    data["version"] = 1;
    for (auto &type : data.at("types"))
    {
        type.erase("spi_attachment");
        for (auto &pin : type.at("pins"))
        {
            pin.erase("required");
            pin.erase("spi_slot");
        }
    }
    const auto catalogue = parsePlanningCatalogue(data.dump());
    REQUIRE(catalogue.has_value());
    CHECK_FALSE(catalogue->has_pin_requirements);
}

TEST_CASE("allocation SDK reserves omitted patch entries and preserves baseline assignments")
{
    const auto catalogue = parsePlanningCatalogue(shipped().dump());
    REQUIRE(catalogue.has_value());
    auto base = fullConfig();
    base.instances->emplace("existing", motor(integer(1), integer(2), integer(0)));
    base.instances->emplace("edited", motor(integer(4), integer(5), integer(1)));
    DeviceConfig patch;
    patch.version = 1;
    patch.instances.emplace().emplace("edited", InstanceConfig{
        "actuator.pwm_dir", "control", {{"pwm_pin", textValue("auto")}},
    });
    patch.instances->emplace("added", motor(textValue("auto"), textValue("auto"), textValue("auto")));
    const AllocationOptions options{.board = &hw::kBoardEsp32s3Devkit, .aux_boards = {},
                                    .baseline = &base, .patch = true, .work_limit = {}};
    const auto result = allocateConfig(*catalogue, patch, options);
    REQUIRE_MESSAGE(result.has_value(), (result ? "" : result.error()[0].path + ": " + result.error()[0].message));
    REQUIRE(result->status == AllocationStatus::Optimal);
    REQUIRE(result->layouts.has_value());
    const auto &resolved = result->layouts->resolved;
    const auto &effective = result->layouts->effective;
    CHECK_FALSE(resolved.loops.has_value());
    CHECK_FALSE(resolved.instances->contains("existing"));
    CHECK(resolved.instances->at("edited").params.size() == 1);
    CHECK(valueOf(resolved, "edited", "pwm_pin") == 4);
    CHECK(valueOf(effective, "edited", "dir_pin") == 5);
    CHECK(valueOf(effective, "existing", "pwm_pin") == 1);
    CHECK(valueOf(resolved, "added", "unit") != 0);
    CHECK(valueOf(resolved, "added", "unit") != 1);
    const auto added_pin = valueOf(resolved, "added", "pwm_pin");
    CHECK((added_pin != 1 && added_pin != 2 && added_pin != 4 && added_pin != 5));
}

TEST_CASE("allocation SDK applies pin completeness and separates auxiliary claims by node")
{
    const auto catalogue = parsePlanningCatalogue(shipped().dump());
    REQUIRE(catalogue.has_value());
    auto config = fullConfig();
    config.instances->emplace("spi", InstanceConfig{"bus.spi", "control", {
        {"sclk", textValue("auto")}, {"mosi", textValue("auto")}, {"miso", textValue("auto")},
        {"unit", textValue("auto")}, {"cs1", textValue("auto")}, {"boot0", ConfigValue{}},
    }});
    config.instances->emplace("i2c", InstanceConfig{"bus.i2c", "control", {
        {"sda", textValue("auto")}, {"scl", textValue("auto")}, {"unit", textValue("auto")},
    }});
    config.instances->emplace("first", InstanceConfig{"link.aux", "control", {
        {"bus", textValue("spi")}, {"node_id", integer(1)}, {"nrst", ConfigValue{}},
    }});
    config.instances->emplace("second", InstanceConfig{"link.aux", "control", {
        {"bus", textValue("i2c")}, {"node_id", integer(8)},
    }});
    const auto aux_servo = [](std::string node) {
        return InstanceConfig{"actuator.aux_servo_pwm", "control", {
            {"node", textValue(std::move(node))}, {"pwm_pin", integer(1)},
            {"unit", textValue("auto")}, {"ledc_timer", textValue("auto")},
        }};
    };
    config.instances->emplace("servo_a", aux_servo("first"));
    config.instances->emplace("servo_b", aux_servo("second"));
    AllocationOptions options{
        .board = &hw::kBoardEsp32s3Devkit,
        .aux_boards = {{"first", {&hw::kBoardEsp32s3AuxDevkitSpi, false}},
                       {"second", {&hw::kBoardEsp32s3AuxDevkitI2c, false}}},
        .work_limit = {},
    };
    SUBCASE("required motor pin")
    {
        auto drive = motor(integer(1), ConfigValue{}, integer(0));
        config.instances->emplace("drive", std::move(drive));
        const auto invalid = allocateConfig(*catalogue, config, options);
        REQUIRE_FALSE(invalid.has_value());
        CHECK(invalid.error()[0].path == "instances.drive.params.dir_pin");
    }
    SUBCASE("required SPI slot through an aux reference")
    {
        config.instances->at("spi").params.erase("cs1");
        const auto invalid = allocateConfig(*catalogue, config, options);
        REQUIRE_FALSE(invalid.has_value());
        CHECK(invalid.error()[0].path == "instances.spi.params.cs1");
    }
    SUBCASE("aux board must match its bus transport")
    {
        options.aux_boards.at("first").board = &hw::kBoardEsp32s3AuxDevkitI2c;
        const auto invalid = allocateConfig(*catalogue, config, options);
        REQUIRE_FALSE(invalid.has_value());
        CHECK(invalid.error()[0].path == "planning.aux_boards.first");
    }
    SUBCASE("optional explicit null and same aux pin on separate nodes")
    {
        const auto result = allocateConfig(*catalogue, config, options);
        REQUIRE_MESSAGE(result.has_value(), (result ? "" : result.error()[0].path + ": " + result.error()[0].message));
        REQUIRE(result->status == AllocationStatus::Optimal);
        const auto &resolved = result->layouts->resolved;
        CHECK(std::holds_alternative<std::monostate>(resolved.instances->at("first").params.at("nrst").value));
        CHECK_FALSE(resolved.instances->at("spi").params.contains("cs0"));
        CHECK(valueOf(resolved, "servo_a", "pwm_pin") == valueOf(resolved, "servo_b", "pwm_pin"));
        CHECK(valueOf(resolved, "servo_a", "unit") == valueOf(resolved, "servo_b", "unit"));
        CHECK(result->work_used < 10'000);
    }
}

TEST_CASE("allocation SDK resolves the unavailable LEDC timer to none on WeAct")
{
    const auto catalogue = parsePlanningCatalogue(shipped().dump());
    REQUIRE(catalogue.has_value());
    auto config = fullConfig();
    config.instances->emplace("servo", InstanceConfig{"actuator.servo_pwm", "control", {
        {"pwm_pin", integer(hw::stm32Pin('A', 8))}, {"unit", textValue("auto")}, {"ledc_timer", textValue("auto")},
    }});
    const auto result = allocateConfig(*catalogue, config, {
        .board = &hw::kBoardWeactMiniStm32h723, .aux_boards = {}, .work_limit = {},
    });
    REQUIRE_MESSAGE(result.has_value(), (result ? "" : result.error()[0].path + ": " + result.error()[0].message));
    REQUIRE(result->status == AllocationStatus::Optimal);
    const auto &resolved = result->layouts->resolved;
    CHECK(valueOf(resolved, "servo", "unit") == 1);
    CHECK(std::holds_alternative<std::monostate>(resolved.instances->at("servo").params.at("ledc_timer").value));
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

TEST_CASE("allocation SDK uses the pending snapshot and reserves both UART pin pairs")
{
    auto data = shipped();
    data["common_hash"] = 0x1234;
    typeNamed(data, "system")["hash"] = 42;
    typeNamed(data, "loop")["hash"] = 77;
    typeNamed(data, "actuator.pwm_dir")["hash"] = 99;
    const auto catalogue = parsePlanningCatalogue(data.dump());
    REQUIRE(catalogue.has_value());
    DeviceSnapshot snapshot;
    for (const auto id : {defs::kSystemTypeId, defs::kLoopTypeId, defs::actuator_pwm_dir::kTypeId})
    {
        snapshot.types.emplace(id, catalogue->types.at(id).config);
    }
    const auto &board = hw::kBoardEsp32s3Devkit;
    snapshot.info.descriptor_hash = 0x57a9e08cU; // zlib over the three records above.
    snapshot.info.platform.board_id = static_cast<uint16_t>(board.id);
    snapshot.info.platform.hwcaps_hash = board.hash;
    snapshot.info.platform.link_transport = static_cast<uint8_t>(hw::LinkTransport::Uart);
    const auto loadDefaults = [&](uint8_t type, std::map<uint16_t, Value> &params) {
        for (const auto &[id, item] : snapshot.types.at(type).items)
        {
            if (item.descriptor.kind == ItemKind::Param)
            {
                params.emplace(id, decodeValue(item.descriptor.value_type, item.descriptor.default_bits));
            }
        }
    };
    loadDefaults(defs::kSystemTypeId, snapshot.system_params);
    snapshot.pending_system_params = snapshot.system_params;
    snapshot.system_params[defs::system::kLinkTxPin] = uint8_t{1};
    snapshot.system_params[defs::system::kLinkRxPin] = uint8_t{2};
    snapshot.pending_system_params[defs::system::kLinkTxPin] = uint8_t{4};
    snapshot.pending_system_params[defs::system::kLinkRxPin] = uint8_t{5};
    ModelInstance loop{{defs::kLoopTypeId, 0, 0, 0, "control"}, {}};
    loadDefaults(defs::kLoopTypeId, loop.params);
    snapshot.pending.emplace(InstanceKey{defs::kLoopTypeId, 0}, std::move(loop));
    auto patch = fullConfig();
    patch.loops.reset();
    for (const uint8_t reserved : {1, 2, 4, 5})
    {
        patch.instances->insert_or_assign("drive", motor(integer(reserved), integer(6), integer(0)));
        const auto result = allocateConfig(*catalogue, patch, {
            .aux_boards = {}, .snapshot = &snapshot, .patch = true, .work_limit = {},
        });
        REQUIRE_MESSAGE(result.has_value(), (result ? "" : result.error()[0].path + ": " + result.error()[0].message));
        REQUIRE(result->status == AllocationStatus::Infeasible);
        CHECK_FALSE(result->layouts.has_value());
        REQUIRE(result->diagnostics.size() == 1);
        CHECK(result->diagnostics[0].resource.pin == reserved);
        CHECK(result->diagnostics[0].resource.conflict == hw::ConflictKind::PinReserved);
    }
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
