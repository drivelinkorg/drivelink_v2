#include "doctest.h"
#include "drivelink/allocation.hpp"
#include "drivelink/planning_data.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/gen/type_actuator_pwm_dir.hpp"
#include "drivelink/protocol/gen/type_bus_spi.hpp"
#include "drivelink/protocol/gen/type_link_aux.hpp"
#include "drivelink/protocol/gen/type_system.hpp"

#include <algorithm>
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

uint32_t expectedDescriptorHash(const PlanningCatalogue &catalogue, const DeviceSnapshot &snapshot)
{
    uint32_t crc = catalogue.common_hash;
    for (const auto &[id, _] : snapshot.types)
    {
        const uint32_t hash = catalogue.types.at(id).hash;
        const std::array<uint8_t, 6> entry{
            id,
            static_cast<uint8_t>(hash & 0xFFU),
            static_cast<uint8_t>((hash >> 8U) & 0xFFU),
            static_cast<uint8_t>((hash >> 16U) & 0xFFU),
            static_cast<uint8_t>((hash >> 24U) & 0xFFU),
            0,
        };
        uint32_t state = ~crc;
        for (const uint8_t byte : entry)
        {
            state ^= byte;
            for (int bit = 0; bit < 8; ++bit)
            {
                state = (state >> 1U) ^ ((state & 1U) ? 0xEDB88320U : 0U);
            }
        }
        crc = ~state;
    }
    return crc;
}

// The layouts of a plan that must succeed.
AllocationLayouts planned(const PlanningCatalogue &catalogue, const DeviceConfig &patch, const AllocationOptions &options)
{
    const auto result = allocateConfig(catalogue, patch, options);
    REQUIRE_MESSAGE(result, (result ? "" : result.error().front().path + ": " + result.error().front().message));
    REQUIRE(result->layouts);
    return *result->layouts;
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

TEST_CASE("selected allocation preserves partial peers and ignores independent aux declarations")
{
    const auto catalogue = parsePlanningCatalogue(shipped().dump());
    REQUIRE(catalogue);
    auto base = fullConfig();
    base.instances->emplace("selected", motor({}, integer(5), {}));
    base.instances->emplace("other", motor(integer(4), {}, integer(0)));
    base.instances->emplace("bus", InstanceConfig{"bus.spi", "control", {}});
    base.instances->emplace("node", InstanceConfig{"link.aux", "control", {{"bus", textValue("bus")}}});
    base.instances->emplace("remote", InstanceConfig{"actuator.aux_servo_pwm", "control", {{"node", textValue("node")}}});

    DeviceConfig patch;
    patch.version = 1;
    patch.instances.emplace().emplace("selected", InstanceConfig{"actuator.pwm_dir", "control", {
        {"pwm_pin", textValue("auto")}, {"unit", textValue("auto")},
    }});
    AllocationOptions opts{.board = &hw::kBoardEsp32s3Devkit, .baseline = &base, .patch = true};
    CHECK_FALSE(allocateConfig(*catalogue, patch, opts));
    opts.target_instances = {"selected"};
    const auto result = planned(*catalogue, patch, opts);
    CHECK(valueOf(result.resolved, "selected", "pwm_pin") != 4);
    CHECK(valueOf(result.resolved, "selected", "unit") != 0);
    CHECK(valueOf(result.effective, "selected", "dir_pin") == 5);
    CHECK(result.resolved.instances->size() == 1);
    CHECK(valueOf(result.effective, "other", "pwm_pin") == 4);

    patch.instances->at("selected").params["pwm_pin"] = integer(4);
    const auto conflict = allocateConfig(*catalogue, patch, opts);
    REQUIRE(conflict);
    CHECK(conflict->status == AllocationStatus::Infeasible);

    opts.target_instances = {"remote"};
    patch.instances->clear();
    patch.instances->emplace("remote", InstanceConfig{"actuator.aux_servo_pwm", "control", {
        {"pwm_pin", textValue("auto")}, {"unit", textValue("auto")}, {"ledc_timer", textValue("auto")},
    }});
    opts.aux_boards.emplace("node", PlanningAuxBoard{&hw::kBoardEsp32s3AuxDevkitSpi, false});
    const auto missing_bus_pins = allocateConfig(*catalogue, patch, opts);
    REQUIRE_FALSE(missing_bus_pins);
    CHECK(missing_bus_pins.error().front().path.find("instances.bus.params.") == 0);
}

TEST_CASE("selected allocation plans several instances together and can drop their assignments")
{
    const auto catalogue = parsePlanningCatalogue(shipped().dump());
    REQUIRE(catalogue);
    auto base = fullConfig();
    base.instances->emplace("bus", InstanceConfig{"bus.spi", "control", {}});
    base.instances->emplace("node", InstanceConfig{"link.aux", "control", {{"bus", textValue("bus")}, {"node_id", integer(0)}}});
    base.instances->emplace("remote", InstanceConfig{"actuator.aux_servo_pwm", "control", {{"node", textValue("node")}}});
    base.instances->emplace("wired", motor(integer(4), integer(5), integer(0)));
    base.instances->emplace("moved", motor(integer(17), integer(18), integer(3)));
    base.instances->emplace("unfinished", InstanceConfig{"feedback.quadrature", "control", {}});
    DeviceConfig patch;
    patch.version = 1;
    patch.instances.emplace().emplace("bus", InstanceConfig{"bus.spi", "control", {
        {"sclk", textValue("auto")}, {"mosi", textValue("auto")}, {"miso", textValue("auto")},
        {"cs0", textValue("auto")}, {"unit", textValue("auto")},
    }});
    patch.instances->emplace("remote", InstanceConfig{"actuator.aux_servo_pwm", "control", {
        {"pwm_pin", textValue("auto")}, {"unit", textValue("auto")}, {"ledc_timer", textValue("auto")},
    }});
    patch.instances->emplace("moved", motor(textValue("auto"), textValue("auto"), textValue("auto")));
    AllocationOptions opts{.board = &hw::kBoardEsp32s3Devkit, .baseline = &base, .patch = true,
                           .target_instances = {"bus", "remote", "moved"}};
    opts.aux_boards.emplace("node", PlanningAuxBoard{&hw::kBoardEsp32s3AuxDevkitSpi, false});
    const auto kept = planned(*catalogue, patch, opts);
    CHECK(valueOf(kept.resolved, "moved", "pwm_pin") == 17);
    CHECK(valueOf(kept.resolved, "remote", "pwm_pin") != hw::kNoPin);
    CHECK(kept.resolved.instances->size() == 3);

    opts.reassign = true;
    const auto fresh = planned(*catalogue, patch, opts);
    CHECK(valueOf(fresh.resolved, "moved", "unit") != 3);
    CHECK(valueOf(fresh.effective, "wired", "pwm_pin") == 4);
    CHECK_FALSE(fresh.effective.instances->at("unfinished").params.contains("pin_a"));

    // The targets and the patch name the same instances.
    opts.target_instances.erase("moved");
    CHECK_FALSE(allocateConfig(*catalogue, patch, opts));
}

TEST_CASE("selected allocation reserves the missing half of a partial peer's claim")
{
    const auto catalogue = parsePlanningCatalogue(shipped().dump());
    REQUIRE(catalogue);
    const auto autoMotor = [] {
        DeviceConfig patch;
        patch.version = 1;
        patch.instances.emplace().emplace("selected", InstanceConfig{"actuator.pwm_dir", "control", {
            {"pwm_pin", textValue("auto")}, {"dir_pin", textValue("auto")}, {"unit", textValue("auto")},
        }});
        return patch;
    };

    // A unit chosen before its pins stays reserved, and its pins stay unset.
    for (const uint64_t fixed : {0u, 1u})
    {
        CAPTURE(fixed);
        auto base = fullConfig();
        base.instances->emplace("other", InstanceConfig{"actuator.pwm_dir", "control", {{"unit", integer(fixed)}}});
        base.instances->emplace("selected", InstanceConfig{"actuator.pwm_dir", "control", {}});
        const AllocationOptions opts{.board = &hw::kBoardEsp32s3Devkit, .baseline = &base, .patch = true,
                                     .target_instances = {"selected"}};
        const auto result = planned(*catalogue, autoMotor(), opts);
        CHECK(valueOf(result.resolved, "selected", "unit") != fixed);
        CHECK_FALSE(result.effective.instances->at("other").params.contains("pwm_pin"));
        CHECK(result.resolved.instances->size() == 1);
    }

    // A pin chosen before its unit leaves an unrelated encoder free to plan.
    auto base = fullConfig();
    base.instances->emplace("other", InstanceConfig{"actuator.pwm_dir", "control", {
        {"pwm_pin", integer(4)}, {"dir_pin", integer(5)},
    }});
    base.instances->emplace("encoder", InstanceConfig{"feedback.quadrature", "control", {}});
    DeviceConfig patch;
    patch.version = 1;
    patch.instances.emplace().emplace("encoder", InstanceConfig{"feedback.quadrature", "control", {
        {"pin_a", textValue("auto")}, {"pin_b", textValue("auto")}, {"unit", textValue("auto")},
    }});
    AllocationOptions opts{.board = &hw::kBoardEsp32s3Devkit, .baseline = &base, .patch = true};
    const auto full = allocateConfig(*catalogue, patch, opts);
    REQUIRE_FALSE(full);
    opts.target_instances = {"encoder"};
    const auto result = planned(*catalogue, patch, opts);
    for (const auto *pin : {"pin_a", "pin_b"})
    {
        CHECK(valueOf(result.resolved, "encoder", pin) != 4);
        CHECK(valueOf(result.resolved, "encoder", pin) != 5);
    }
    CHECK_FALSE(result.effective.instances->at("other").params.contains("unit"));

    // Fixed alternate functions: a timer chosen first stays reserved on the H723.
    auto h723 = fullConfig();
    h723.instances->emplace("other", InstanceConfig{"feedback.quadrature", "control", {{"unit", integer(2)}}});
    h723.instances->emplace("encoder", InstanceConfig{"feedback.quadrature", "control", {}});
    const AllocationOptions weact{.board = &hw::kBoardWeactMiniStm32h723, .baseline = &h723, .patch = true,
                                  .target_instances = {"encoder"}};
    const auto timer = planned(*catalogue, patch, weact);
    CHECK(valueOf(timer.resolved, "encoder", "unit") != 2);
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
    auto &servo = typeNamed(data, "actuator.servo_pwm")["pins"][0];
    auto &node = typeNamed(data, "link.aux");
    SUBCASE("an output pin without a drive") { servo.erase("drive"); failsAt(data, "drive"); }
    SUBCASE("a drive that isn't a drive setting") { servo["drive"] = 2; failsAt(data, "drive"); }
    SUBCASE("a drive on an input pin")
    {
        typeNamed(data, "feedback.aux_quadrature")["pins"][0]["drive"] = 1;
        failsAt(data, "drive");
    }
    SUBCASE("one drive setting for two pins")
    {
        auto &pins = typeNamed(data, "actuator.pwm_dir")["pins"];
        pins[1]["drive"] = pins[0]["drive"];
        failsAt(data, "pins[1].drive");
    }
    SUBCASE("a link drive that is a pin's") { node["link_drives"][0]["param"] = 5; failsAt(data, "link_drives[0].param"); }
    SUBCASE("a link drive on a pin the aux doesn't drive") { node["link_drives"][0]["function"] = "spi_mosi"; failsAt(data, "link_drives[0].function"); }
    SUBCASE("two link drives for one pin") { node["link_drives"][1]["function"] = "spi_miso"; failsAt(data, "link_drives[1].function"); }
    SUBCASE("a link drive without a bus") { node["spi_attachment"] = nullptr; failsAt(data, "link_drives"); }
    SUBCASE("missing link drives") { node.erase("link_drives"); failsAt(data, "link_drives"); }
    SUBCASE("a clock that isn't a signal") { typeNamed(data, "bus.spi")["clock"] = 10; failsAt(data, "clock"); }
}

TEST_CASE("the catalogue names the drive settings of pins and link roles, and a bus's clock")
{
    const auto catalogue = parsePlanningCatalogue(shipped().dump());
    REQUIRE(catalogue.has_value());
    const auto named = [&](std::string_view name) -> const PlanningType & {
        return std::ranges::find_if(catalogue->types, [&](const auto &type) {
            return type.second.config.descriptor.name == name;
        })->second;
    };
    const auto &spi = named("bus.spi");
    CHECK(spi.config.items.at(spi.clock_signal_id).descriptor.name == "actual_clock_hz");
    CHECK(named("bus.i2c").clock_signal_id == hw::kNoParamId);
    const auto &node = named("link.aux");
    std::map<hw::PinFunction, std::string> roles;
    for (const auto &role : node.link_drives) { roles[role.function] = node.config.items.at(role.param_id).descriptor.name; }
    CHECK(roles == std::map<hw::PinFunction, std::string>{{hw::PinFunction::SpiMiso, "miso.drive"},
        {hw::PinFunction::I2cSda, "sda.drive"}, {hw::PinFunction::I2cScl, "scl.drive"}});
    // The generated name joins each pin and its setting.
    for (const auto &[id, type] : catalogue->types)
    {
        for (const auto &pin : type.pins)
        {
            CHECK(hw::isOutputFunction(pin.function) == (pin.drive_param_id != hw::kNoParamId));
            if (pin.drive_param_id == hw::kNoParamId) { continue; }
            CHECK(type.config.items.at(pin.drive_param_id).descriptor.name ==
                  type.config.items.at(pin.param_id).descriptor.name + ".drive");
        }
    }
}

namespace
{
using Fn = hw::PinFunction;
using Level = hw::DriveLevel;

std::vector<Level> levelsOf(const PinDrive &drive)
{
    std::vector<Level> levels;
    for (const auto *level : drive.levels) { levels.push_back(level->level); }
    return levels;
}
const std::vector<Level> kAllLevels{Level::Low, Level::Medium, Level::High, Level::VeryHigh};
} // namespace

TEST_CASE("a pin's drive levels and auto's choice are the firmware's")
{
    const auto &h723 = *hw::kBoardWeactMiniStm32h723.mcu;
    const auto pa5 = hw::stm32Pin('A', 5);
    const auto automatic = [](const hw::Mcu &mcu, uint8_t pin, Fn function, uint32_t hz) {
        const auto drive = pinDrive(mcu, pin, function, hz);
        CHECK(drive.automatic == hw::resolveDrive(mcu, pin, function, Level::Auto, hz));
        return drive.automatic->level;
    };
    CHECK(levelsOf(pinDrive(h723, pa5, Fn::SpiSclk)) == kAllLevels);
    CHECK(automatic(h723, pa5, Fn::SpiSclk, 0) == Level::Medium);
    CHECK(automatic(h723, pa5, Fn::SpiSclk, 30'000'000) == Level::Medium);
    CHECK(automatic(h723, pa5, Fn::SpiSclk, 30'000'001) == Level::High);
    // The aux's own link pins, on its board.
    const auto &f411 = hw::kBoardWeactBlackpillF411AuxSpi;
    CHECK(automatic(*f411.mcu, hw::linkPin(f411, Fn::SpiMiso), Fn::SpiMiso, 12'500'000) == Level::Medium);
    CHECK(automatic(*f411.mcu, hw::linkPin(f411, Fn::SpiMiso), Fn::SpiMiso, 12'500'001) == Level::High);
    // Only an SPI pin follows the clock.
    for (const auto function : {Fn::I2cSda, Fn::MotorPwm, Fn::GpioOut, Fn::GpioOpenDrain})
    {
        CHECK_FALSE(pinDrive(h723, pa5, function, 60'000'000).follows_clock);
        CHECK(automatic(h723, pa5, function, 60'000'000) == automatic(h723, pa5, function, 0));
    }
    // A pin with a limit, and an unset one.
    CHECK(levelsOf(pinDrive(h723, hw::stm32Pin('C', 13), Fn::GpioOut)) == std::vector{Level::Low});
    CHECK(levelsOf(pinDrive(h723, hw::kNoPin, Fn::SpiSclk)) == kAllLevels);
    CHECK(pinDrive(h723, hw::kNoPin, Fn::SpiSclk).automatic == nullptr);
    CHECK(pinDrive(h723, 0xF0, Fn::SpiSclk).levels.empty());
}

TEST_CASE("a level is rated below the clock only on a pin that follows it")
{
    const auto below = [](const hw::Mcu &mcu, uint8_t pin, Fn function, Level level, uint32_t hz) {
        return ratedBelowClock(pinDrive(mcu, pin, function, hz), *hw::findDriveLevel(mcu, level), hz);
    };
    const auto &h723 = *hw::kBoardWeactMiniStm32h723.mcu;
    const auto &f411 = *hw::kBoardWeactBlackpillF411AuxSpi.mcu;
    const auto pin = hw::stm32Pin('B', 14);
    for (const auto *mcu : {&h723, &f411})
    {
        const Fn function = mcu == &h723 ? Fn::SpiSclk : Fn::SpiMiso;
        for (const auto &level : mcu->drive.levels)
        {
            CAPTURE(int(level.level));
            const uint32_t rated = level.rated_mhz * 1'000'000U;
            CHECK_FALSE(below(*mcu, pin, function, level.level, rated - 1U));
            CHECK_FALSE(below(*mcu, pin, function, level.level, rated));
            CHECK(below(*mcu, pin, function, level.level, rated + 1U));
            CHECK_FALSE(below(*mcu, pin, function, level.level, 0));
        }
    }
    for (const auto function : {Fn::I2cSda, Fn::ServoPwm, Fn::GpioOut, Fn::GpioOpenDrain})
    {
        CHECK_FALSE(below(h723, pin, function, Level::Low, 60'000'000));
    }
    // The ESP32-S3 has currents and no ratings.
    const auto &s3 = *hw::kBoardEsp32s3Devkit.mcu;
    const auto drive = pinDrive(s3, 12, Fn::SpiSclk, 80'000'000);
    CHECK_FALSE(drive.follows_clock);
    CHECK(drive.automatic->level == Level::High);
    for (const auto *level : drive.levels)
    {
        CHECK(level->current_ma != 0);
        CHECK_FALSE(ratedBelowClock(drive, *level, 80'000'000));
    }
    CHECK(pinDrive(s3, 17, Fn::SpiSclk).automatic->level == Level::Medium);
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

namespace
{
// Where allocateConfig() refuses its input, and why.
void checkInputRefused(const PlanningCatalogue &catalogue, const DeviceConfig &config, const AllocationOptions &options,
                       std::string_view path, std::string_view message)
{
    const auto result = allocateConfig(catalogue, config, options);
    REQUIRE_FALSE(result);
    CHECK(result.error().front().path == path);
    CHECK(result.error().front().message == message);
}
} // namespace

TEST_CASE("allocation SDK refuses inputs that don't fit together")
{
    auto catalogue = parsePlanningCatalogue(shipped().dump());
    REQUIRE(catalogue);
    const auto &s3 = hw::kBoardEsp32s3Devkit;
    const auto config = fullConfig();
    SUBCASE("a version 1 catalogue")
    {
        catalogue->has_pin_requirements = false;
        checkInputRefused(*catalogue, config, {.board = &s3}, "planning.catalogue",
                          "generate a version 2 catalogue for allocation");
    }
    SUBCASE("a patch without a baseline")
    {
        checkInputRefused(*catalogue, config, {.board = &s3, .patch = true}, "planning.baseline",
                          "use the pending snapshot online or a resolved baseline for offline patches");
    }
    SUBCASE("no main board")
    {
        for (const hw::Board *board : {static_cast<const hw::Board *>(nullptr), &hw::kBoardEsp32s3AuxDevkitSpi,
                                       &hw::kBoardEsp32s3AuxDevkitI2c})
        {
            checkInputRefused(*catalogue, config, {.board = board}, "planning.board", "expected a main controller board");
        }
    }
    SUBCASE("offline link pins for a board without a UART link")
    {
        auto board = s3;
        board.link_tx_pin = board.link_rx_pin = hw::kNoPin;
        checkInputRefused(*catalogue, config, {.board = &board, .offline_link_pins = UartLinkPins{10, 11}},
                          "planning.offline_link_pins", "board offers no UART host link");
    }
    SUBCASE("offline link pins with a live snapshot")
    {
        DeviceSnapshot snapshot;
        snapshot.types.emplace(defs::kLoopTypeId, catalogue->types.at(defs::kLoopTypeId).config);
        snapshot.types.emplace(defs::kSystemTypeId, catalogue->types.at(defs::kSystemTypeId).config);
        snapshot.info.descriptor_hash = expectedDescriptorHash(*catalogue, snapshot);
        snapshot.info.platform.board_id = static_cast<uint16_t>(s3.id);
        snapshot.info.platform.hwcaps_hash = s3.hash;
        checkInputRefused(*catalogue, config, {.snapshot = &snapshot, .offline_link_pins = UartLinkPins{10, 11}},
                          "planning.offline_link_pins", "offline link pins apply only without a live snapshot");
    }
}

TEST_CASE("allocation SDK refuses a remote instance whose node or bus is missing")
{
    const auto catalogue = parsePlanningCatalogue(shipped().dump());
    REQUIRE(catalogue);
    const auto remote = [](std::string node, std::optional<ConfigValue> pin = {}) {
        InstanceConfig servo{"actuator.aux_servo_pwm", "control", {{"node", textValue(std::move(node))}}};
        if (pin) { servo.params["pwm_pin"] = std::move(*pin); }
        return servo;
    };
    auto base = fullConfig();
    base.instances->emplace("bus", InstanceConfig{"bus.spi", "control", {}});
    base.instances->emplace("lost", InstanceConfig{"link.aux", "control", {{"bus", textValue("gone")}}});
    base.instances->emplace("on_bus", remote("bus"));
    base.instances->emplace("on_lost", remote("lost"));
    DeviceConfig patch;
    patch.version = 1;
    AllocationOptions options{.board = &hw::kBoardEsp32s3Devkit, .baseline = &base, .patch = true};
    SUBCASE("a selected instance on something that is no node")
    {
        patch.instances.emplace().emplace("on_bus", remote("bus", textValue("auto")));
        options.target_instances = {"on_bus"};
        checkInputRefused(*catalogue, patch, options, "instances.on_bus.params.node",
                          "expected an auxiliary node in the effective layout");
    }
    SUBCASE("a selected instance on a node without its bus")
    {
        patch.instances.emplace().emplace("on_lost", remote("lost", textValue("auto")));
        options.target_instances = {"on_lost"};
        checkInputRefused(*catalogue, patch, options, "instances.lost", "expected a bus for the auxiliary node");
    }
    SUBCASE("a full layout")
    {
        auto config = fullConfig();
        config.instances->emplace("drive", motor(integer(4), integer(5), integer(0)));
        config.instances->emplace("servo", remote("drive", integer(1)));
        checkInputRefused(*catalogue, config, {.board = &hw::kBoardEsp32s3Devkit}, "instances.servo.params.node",
                          "expected an auxiliary node in the effective layout");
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
    for (const uint8_t reserved : std::array<uint8_t, 4>{1, 2, 4, 5})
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

TEST_CASE("allocation applies the pin groups the device reports closed in GET_INFO")
{
    auto data = shipped();
    data["common_hash"] = 0x1234;
    typeNamed(data, "system")["hash"] = 42;
    typeNamed(data, "loop")["hash"] = 77;
    typeNamed(data, "actuator.pwm_dir")["hash"] = 99;
    auto catalogue = parsePlanningCatalogue(data.dump());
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
    for (const auto &[id, item] : snapshot.types.at(defs::kSystemTypeId).items)
    {
        if (item.descriptor.kind == ItemKind::Param)
        {
            snapshot.system_params.emplace(id, decodeValue(item.descriptor.value_type, item.descriptor.default_bits));
        }
    }
    snapshot.pending_system_params = snapshot.system_params;
    ModelInstance loop{{defs::kLoopTypeId, 0, 0, 0, "control"}, {}};
    for (const auto &[id, item] : snapshot.types.at(defs::kLoopTypeId).items)
    {
        if (item.descriptor.kind == ItemKind::Param)
        {
            loop.params.emplace(id, decodeValue(item.descriptor.value_type, item.descriptor.default_bits));
        }
    }
    snapshot.pending.emplace(InstanceKey{defs::kLoopTypeId, 0}, std::move(loop));
    auto patch = fullConfig();
    patch.loops.reset();
    const auto plan = [&](uint8_t pwm, uint8_t closed) {
        snapshot.info.closed_groups = closed;
        patch.instances->insert_or_assign("drive", motor(integer(pwm), integer(6), integer(0)));
        const auto result = allocateConfig(*catalogue, patch, {
            .aux_boards = {}, .snapshot = &snapshot, .patch = true, .work_limit = {},
        });
        REQUIRE_MESSAGE(result.has_value(), (result ? "" : result.error()[0].path + ": " + result.error()[0].message));
        if (result->status == AllocationStatus::Infeasible)
        {
            REQUIRE(result->diagnostics.size() == 1);
            CHECK(result->diagnostics[0].resource.pin == pwm);
            CHECK(result->diagnostics[0].resource.conflict == hw::ConflictKind::PinReserved);
        }
        return result->status != AllocationStatus::Infeasible;
    };
    using namespace hw::pin_group;
    // GPIO35 is octal PSRAM's SPIIO6, GPIO26 PSRAM's chip select.
    CHECK_FALSE(plan(35, kAll));
    CHECK_FALSE(plan(26, kAll));
    CHECK(plan(35, kPsram));
    CHECK_FALSE(plan(26, kPsram));
    CHECK(plan(35, kNone));
    CHECK(plan(26, kNone));
    CHECK_FALSE(plan(30, kNone)); // a flash pin stays reserved

    // Restrict the PWM choice to grouped pins, fixed flash pins and GPIO38,
    // a board-used header. Even GPIO38 should win over open grouped pins.
    const auto motor_id = defs::actuator_pwm_dir::kTypeId;
    const auto pwm_id = defs::actuator_pwm_dir::kPwmPin;
    auto &range = catalogue->types.at(motor_id).config.items.at(pwm_id).descriptor;
    range.has_min = range.has_max = true;
    range.min_bits = 26;
    range.max_bits = 38;
    snapshot.types.at(motor_id).items.at(pwm_id).descriptor = range;
    snapshot.info.image = "esp32s3";
    const auto automaticPin = [&](uint8_t direction, uint8_t closed) {
        snapshot.info.closed_groups = closed;
        patch.instances->insert_or_assign("drive", motor(textValue("auto"), integer(direction), integer(0)));
        const auto result = allocateConfig(*catalogue, patch, {.snapshot = &snapshot, .patch = true});
        REQUIRE_MESSAGE(result.has_value(), (result ? "" : result.error()[0].path + ": " + result.error()[0].message));
        REQUIRE(result->status == AllocationStatus::Optimal);
        REQUIRE(result->layouts.has_value());
        return static_cast<uint8_t>(valueOf(result->layouts->resolved, "drive", "pwm_pin"));
    };
    CHECK(automaticPin(6, kPsram) == 38); // generic boot found no octal PSRAM
    CHECK(automaticPin(6, kNone) == 38);
    CHECK(hw::pinGroup(board, automaticPin(38, kPsram)) == kOctal); // fallback if GPIO38 is occupied
}

TEST_CASE("a bus type's pins name the transport its auxiliary boards need")
{
    const auto bus = [](std::initializer_list<hw::PinFunction> functions) {
        PlanningType type;
        for (const auto function : functions)
        {
            auto &need = type.pins.emplace_back();
            need.function = function;
        }
        return type;
    };
    CHECK(busLinkTransport(bus({hw::PinFunction::SpiMosi, hw::PinFunction::SpiSclk})) == hw::LinkTransport::SpiSlave);
    CHECK(busLinkTransport(bus({hw::PinFunction::I2cScl, hw::PinFunction::I2cSda})) == hw::LinkTransport::I2cSlave);
    // Neither (a virtual bus without pin metadata) or both: either transport fits.
    CHECK_FALSE(busLinkTransport(bus({})));
    CHECK_FALSE(busLinkTransport(bus({hw::PinFunction::SpiSclk, hw::PinFunction::I2cSda})));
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

TEST_CASE("allocation SDK covers online success, USB link non-reservation, and unverified-aux severities")
{
    auto data = shipped();
    data["common_hash"] = 0x1234;
    typeNamed(data, "system")["hash"] = 42;
    typeNamed(data, "loop")["hash"] = 77;
    typeNamed(data, "actuator.pwm_dir")["hash"] = 99;
    typeNamed(data, "bus.spi")["hash"] = 101;
    typeNamed(data, "link.aux")["hash"] = 102;
    typeNamed(data, "actuator.aux_servo_pwm")["hash"] = 103;
    auto catalogue = parsePlanningCatalogue(data.dump());
    REQUIRE(catalogue.has_value());

    const auto loadDefaults = [&](const ModelType &type, std::map<uint16_t, Value> &params) {
        for (const auto &[id, item] : type.items)
        {
            if (item.descriptor.kind == ItemKind::Param)
            {
                params.emplace(id, decodeValue(item.descriptor.value_type, item.descriptor.default_bits));
            }
        }
    };

    SUBCASE("a known aux board mismatch holds only while its diagnostic is active")
    {
        DeviceSnapshot device;
        for (const auto id : {defs::kSystemTypeId, defs::kLoopTypeId, defs::bus_spi::kTypeId, defs::link_aux::kTypeId})
        {
            device.types.emplace(id, catalogue->types.at(id).config);
        }
        const auto add = [&](uint8_t type, std::string label) -> ModelInstance & {
            ModelInstance entry{{type, 0, 0, 0, std::move(label)}, {}};
            loadDefaults(device.types.at(type), entry.params);
            return device.configured.emplace(InstanceKey{type, 0}, std::move(entry)).first->second;
        };
        loadDefaults(device.types.at(defs::kSystemTypeId), device.system_params);
        add(defs::kLoopTypeId, "control");
        add(defs::bus_spi::kTypeId, "bus");
        add(defs::link_aux::kTypeId, "node").params[defs::link_aux::kBus] = defs::wiringRef(defs::bus_spi::kTypeId, 0);
        const auto effective = exportConfig(device, {.all_params = true});
        REQUIRE(effective);
        CHECK(knownPlanningAuxMismatches(device, *effective).empty());

        constexpr auto code = defs::diag::codes::link_aux::kBoardMismatch;
        auto &diag = device.diagnostics.emplace_back(DiagEntry{static_cast<uint8_t>(code.source), 0, code.code, 0, 1});
        const auto mismatched = [&](uint8_t state) {
            diag.state = state;
            const auto issues = knownPlanningAuxMismatches(device, *effective);
            return issues.size() == 1 && issues.front().path == "planning.aux_boards.node";
        };
        constexpr uint8_t raised = DiagEntry::kOccurred | DiagEntry::kActive;
        CHECK(mismatched(raised));
        CHECK_FALSE(mismatched(DiagEntry::kOccurred)); // Cleared by a matching HELLO.
        CHECK(mismatched(raised));                     // Active again.
        CHECK(mismatched(DiagEntry::kActive));         // diag.CLEAR drops occurred, not the condition.
    }

    SUBCASE("online UART pending preferences and four-pin link reservation on auto pins")
    {
        auto subset_data = shipped();
        subset_data["common_hash"] = 0x1234;
        typeNamed(subset_data, "system")["hash"] = 42;
        typeNamed(subset_data, "loop")["hash"] = 77;
        typeNamed(subset_data, "actuator.pwm_dir")["hash"] = 99;
        const auto sub_cat = parsePlanningCatalogue(subset_data.dump());
        REQUIRE(sub_cat.has_value());
        DeviceSnapshot snapshot;
        for (const auto id : {defs::kSystemTypeId, defs::kLoopTypeId, defs::actuator_pwm_dir::kTypeId})
        {
            snapshot.types.emplace(id, sub_cat->types.at(id).config);
        }
        const auto &board = hw::kBoardEsp32s3Devkit;
        snapshot.info.descriptor_hash = 0x57a9e08cU;
        snapshot.info.platform.board_id = static_cast<uint16_t>(board.id);
        snapshot.info.platform.hwcaps_hash = board.hash;
        snapshot.info.platform.link_transport = static_cast<uint8_t>(hw::LinkTransport::Uart);
        loadDefaults(snapshot.types.at(defs::kSystemTypeId), snapshot.system_params);
        snapshot.pending_system_params = snapshot.system_params;
        snapshot.system_params[defs::system::kLinkTxPin] = uint8_t{1};
        snapshot.system_params[defs::system::kLinkRxPin] = uint8_t{2};
        snapshot.pending_system_params[defs::system::kLinkTxPin] = uint8_t{4};
        snapshot.pending_system_params[defs::system::kLinkRxPin] = uint8_t{5};
        ModelInstance loop{{defs::kLoopTypeId, 0, 0, 0, "control"}, {}};
        loadDefaults(snapshot.types.at(defs::kLoopTypeId), loop.params);
        snapshot.pending.emplace(InstanceKey{defs::kLoopTypeId, 0}, std::move(loop));
        ModelInstance existing{{defs::actuator_pwm_dir::kTypeId, 0, 0, 0, "drive"}, {}};
        loadDefaults(snapshot.types.at(defs::actuator_pwm_dir::kTypeId), existing.params);
        existing.params[defs::actuator_pwm_dir::kPwmPin] = uint8_t{6};
        existing.params[defs::actuator_pwm_dir::kDirPin] = uint8_t{7};
        existing.params[defs::actuator_pwm_dir::kUnit] = uint8_t{2};
        snapshot.pending.emplace(InstanceKey{defs::actuator_pwm_dir::kTypeId, 0}, std::move(existing));

        DeviceConfig desired;
        desired.version = 1;
        desired.instances.emplace().emplace("drive", motor(textValue("auto"), textValue("auto"), textValue("auto")));
        desired.instances->emplace("fresh", motor(textValue("auto"), textValue("auto"), textValue("auto")));
        const auto res = allocateConfig(*sub_cat, desired, {.snapshot = &snapshot, .patch = true});
        REQUIRE_MESSAGE(res.has_value(), (res ? "" : res.error()[0].path + ": " + res.error()[0].message));
        REQUIRE(res->status == AllocationStatus::Optimal);
        REQUIRE(res->layouts.has_value());
        const auto &resolved = res->layouts->resolved;
        CHECK(valueOf(resolved, "drive", "pwm_pin") == 6);
        CHECK(valueOf(resolved, "drive", "dir_pin") == 7);
        CHECK(valueOf(resolved, "drive", "unit") == 2);
        for (const auto *name : {"pwm_pin", "dir_pin"})
        {
            const uint64_t p = valueOf(resolved, "fresh", name);
            CHECK((p != 1 && p != 2 && p != 4 && p != 5));
        }
    }

    SUBCASE("online USB CDC board reserves no UART link pins")
    {
        auto subset_data = shipped();
        subset_data["common_hash"] = 0x1234;
        typeNamed(subset_data, "system")["hash"] = 42;
        typeNamed(subset_data, "loop")["hash"] = 77;
        typeNamed(subset_data, "actuator.pwm_dir")["hash"] = 99;
        const auto sub_cat = parsePlanningCatalogue(subset_data.dump());
        REQUIRE(sub_cat.has_value());
        DeviceSnapshot snapshot;
        for (const auto id : {defs::kSystemTypeId, defs::kLoopTypeId, defs::actuator_pwm_dir::kTypeId})
        {
            snapshot.types.emplace(id, sub_cat->types.at(id).config);
        }
        const auto &board = hw::kBoardWeactMiniStm32h723;
        snapshot.info.descriptor_hash = 0x57a9e08cU;
        snapshot.info.platform.board_id = static_cast<uint16_t>(board.id);
        snapshot.info.platform.hwcaps_hash = board.hash;
        snapshot.info.platform.link_transport = static_cast<uint8_t>(hw::LinkTransport::UsbCdc);
        loadDefaults(snapshot.types.at(defs::kSystemTypeId), snapshot.system_params);
        // The board's USB link: the UART option's pins stay module pins (multi_controller/D-169).
        const auto &transport = snapshot.types.at(defs::kSystemTypeId).items.at(defs::system::kLinkTransport).descriptor;
        snapshot.system_params[defs::system::kLinkTransport] =
            decodeValue(transport.value_type, static_cast<uint32_t>(hw::LinkTransport::UsbCdc));
        snapshot.pending_system_params = snapshot.system_params;
        snapshot.system_params[defs::system::kLinkTxPin] = uint8_t{hw::stm32Pin('A', 0)};
        snapshot.system_params[defs::system::kLinkRxPin] = uint8_t{hw::stm32Pin('A', 1)};
        snapshot.pending_system_params[defs::system::kLinkTxPin] = uint8_t{hw::stm32Pin('A', 2)};
        snapshot.pending_system_params[defs::system::kLinkRxPin] = uint8_t{hw::stm32Pin('A', 3)};
        ModelInstance loop{{defs::kLoopTypeId, 0, 0, 0, "control"}, {}};
        loadDefaults(snapshot.types.at(defs::kLoopTypeId), loop.params);
        snapshot.pending.emplace(InstanceKey{defs::kLoopTypeId, 0}, std::move(loop));

        DeviceConfig desired;
        desired.version = 1;
        desired.instances.emplace().emplace(
            "drive", motor(integer(hw::stm32Pin('A', 0)), integer(hw::stm32Pin('A', 1)), integer(2)));
        const auto res = allocateConfig(*sub_cat, desired, {.snapshot = &snapshot, .patch = true});
        REQUIRE_MESSAGE(res.has_value(), (res ? "" : res.error()[0].path + ": " + res.error()[0].message));
        CHECK_MESSAGE(res->status == AllocationStatus::Optimal,
                      (res->diagnostics.empty() ? "" : res->diagnostics[0].path + ": " + res->diagnostics[0].message));
    }

    SUBCASE("unverified aux emits Warning and Infeasible puts Error before Warning")
    {
        DeviceSnapshot snapshot;
        for (const auto &[id, ptype] : catalogue->types)
        {
            const auto &name = ptype.config.descriptor.name;
            if (name == "system" || name == "loop" || name == "actuator.pwm_dir" ||
                name == "bus.spi" || name == "link.aux" || name == "actuator.aux_servo_pwm")
            {
                snapshot.types.emplace(id, ptype.config);
            }
        }
        const auto &board = hw::kBoardEsp32s3Devkit;
        snapshot.info.descriptor_hash = expectedDescriptorHash(*catalogue, snapshot);
        snapshot.info.platform.board_id = static_cast<uint16_t>(board.id);
        snapshot.info.platform.hwcaps_hash = board.hash;
        snapshot.info.platform.link_transport = static_cast<uint8_t>(hw::LinkTransport::UsbCdc);
        loadDefaults(snapshot.types.at(defs::kSystemTypeId), snapshot.system_params);
        snapshot.pending_system_params = snapshot.system_params;
        ModelInstance loop{{defs::kLoopTypeId, 0, 0, 0, "control"}, {}};
        loadDefaults(snapshot.types.at(defs::kLoopTypeId), loop.params);
        snapshot.pending.emplace(InstanceKey{defs::kLoopTypeId, 0}, std::move(loop));

        DeviceConfig config = fullConfig();
        config.instances->emplace("spi", InstanceConfig{"bus.spi", "control", {
            {"sclk", integer(4)}, {"mosi", integer(5)}, {"miso", integer(6)},
            {"unit", integer(2)}, {"cs0", integer(7)}, {"boot0", ConfigValue{}},
        }});
        config.instances->emplace("aux0", InstanceConfig{"link.aux", "control", {
            {"bus", textValue("spi")}, {"node_id", integer(0)}, {"nrst", ConfigValue{}},
        }});
        config.instances->emplace("servo", InstanceConfig{"actuator.aux_servo_pwm", "control", {
            {"node", textValue("aux0")}, {"pwm_pin", textValue("auto")},
            {"unit", textValue("auto")}, {"ledc_timer", textValue("auto")},
        }});
        const AllocationOptions options{
            .aux_boards = {{"aux0", {&hw::kBoardEsp32s3AuxDevkitSpi, false}}},
            .snapshot = &snapshot,
        };
        const auto ok = allocateConfig(*catalogue, config, options);
        REQUIRE_MESSAGE(ok.has_value(), (ok ? "" : ok.error()[0].path + ": " + ok.error()[0].message));
        CHECK(ok->status == AllocationStatus::Optimal);
        REQUIRE(ok->diagnostics.size() == 1);
        CHECK(ok->diagnostics[0].severity == AllocationDiagnosticSeverity::Warning);
        CHECK(ok->diagnostics[0].domain == "aux0");
        CHECK(ok->diagnostics[0].message.find("no matching live identity") != std::string::npos);

        // Now force a pin conflict on the main board too: Error must precede Warning.
        config.instances->emplace("drive", motor(integer(4), integer(8), integer(0)));
        const auto conflict = allocateConfig(*catalogue, config, options);
        REQUIRE(conflict.has_value());
        CHECK(conflict->status == AllocationStatus::Infeasible);
        REQUIRE(conflict->diagnostics.size() == 2);
        CHECK(conflict->diagnostics[0].severity == AllocationDiagnosticSeverity::Error);
        CHECK(conflict->diagnostics[1].severity == AllocationDiagnosticSeverity::Warning);
        CHECK(conflict->diagnostics[1].domain == "aux0");
    }
}

TEST_CASE("allocation SDK prevents main-domain starvation of aux nodes and handles budget limits")
{
    const auto catalogue = parsePlanningCatalogue(shipped().dump());
    REQUIRE(catalogue.has_value());

    DeviceConfig config = fullConfig();
    config.instances->emplace("s0", InstanceConfig{"actuator.servo_pwm", "control", {
        {"pwm_pin", textValue("auto")}, {"unit", textValue("auto")}, {"ledc_timer", textValue("auto")},
        {"pwm_freq_hz", integer(50)},
    }});
    config.instances->emplace("s1", InstanceConfig{"actuator.servo_pwm", "control", {
        {"pwm_pin", textValue("auto")}, {"unit", textValue("auto")}, {"ledc_timer", textValue("auto")},
        {"pwm_freq_hz", integer(100)},
    }});
    config.instances->emplace("drive", motor(textValue("auto"), textValue("auto"), textValue("auto")));
    config.instances->emplace("enc", InstanceConfig{"feedback.quadrature", "control", {
        {"pin_a", textValue("auto")}, {"pin_b", textValue("auto")}, {"unit", textValue("auto")},
    }});
    config.instances->emplace("spi", InstanceConfig{"bus.spi", "control", {
        {"sclk", textValue("auto")}, {"mosi", textValue("auto")}, {"miso", textValue("auto")},
        {"unit", textValue("auto")}, {"cs0", textValue("auto")}, {"boot0", ConfigValue{}},
    }});
    config.instances->emplace("aux0", InstanceConfig{"link.aux", "control", {
        {"bus", textValue("spi")}, {"node_id", integer(0)}, {"nrst", ConfigValue{}},
    }});
    config.instances->emplace("aux_servo", InstanceConfig{"actuator.aux_servo_pwm", "control", {
        {"node", textValue("aux0")}, {"pwm_pin", textValue("auto")},
        {"unit", textValue("auto")}, {"ledc_timer", textValue("auto")},
    }});

    SUBCASE("fair-share rollover lets aux succeed without starving on a bounded budget")
    {
        // Tight budget big enough for aux0 (~866) + WeAct main feasibility, small enough that main hits budget.
        constexpr size_t limit = 20'000;
        const auto res = allocateConfig(*catalogue, config, {
            .board = &hw::kBoardWeactMiniStm32h723,
            .aux_boards = {{"aux0", {&hw::kBoardEsp32s3AuxDevkitSpi, false}}},
            .work_limit = limit,
        });
        REQUIRE_MESSAGE(res.has_value(), (res ? "" : res.error()[0].path + ": " + res.error()[0].message));
        CHECK((res->status == AllocationStatus::Optimal || res->status == AllocationStatus::Feasible));
        CHECK(res->work_used <= limit);
        REQUIRE(res->layouts.has_value());
        CHECK(res->layouts->resolved.instances->at("aux_servo").params.at("pwm_pin").value != ConfigScalar{std::string("auto")});
    }

    SUBCASE("budget outcomes at SDK level: Feasible, Exhausted, and zero-budget fixed")
    {
        auto weact_dense = fullConfig();
        for (int i = 0; i < 4; ++i)
        {
            weact_dense.instances->emplace("s" + std::to_string(i), InstanceConfig{"actuator.servo_pwm", "control", {
                {"pwm_pin", textValue("auto")}, {"unit", textValue("auto")}, {"ledc_timer", textValue("auto")},
                {"pwm_freq_hz", integer(i < 2 ? 50 : 100)},
            }});
        }
        weact_dense.instances->emplace("enc", InstanceConfig{"feedback.quadrature", "control", {
            {"pin_a", textValue("auto")}, {"pin_b", textValue("auto")}, {"unit", textValue("auto")},
        }});

        const auto zero_auto = allocateConfig(*catalogue, weact_dense, {
            .board = &hw::kBoardWeactMiniStm32h723, .work_limit = 0,
        });
        REQUIRE(zero_auto.has_value());
        CHECK(zero_auto->status == AllocationStatus::Exhausted);
        CHECK_FALSE(zero_auto->layouts.has_value());
        REQUIRE(zero_auto->diagnostics.size() == 1);
        CHECK(zero_auto->diagnostics[0].severity == AllocationDiagnosticSeverity::Error);

        auto s3_fixed = fullConfig();
        s3_fixed.instances->emplace("drive", motor(integer(4), integer(5), integer(0)));
        const auto zero_fixed = allocateConfig(*catalogue, s3_fixed, {
            .board = &hw::kBoardEsp32s3Devkit, .work_limit = 0,
        });
        REQUIRE(zero_fixed.has_value());
        CHECK(zero_fixed->status == AllocationStatus::Optimal);
        CHECK(zero_fixed->work_used == 0);
        REQUIRE(zero_fixed->layouts.has_value());

        // Low nonzero limit stops on Feasible on WeAct multi-servo/encoder layout.
        const auto partial = allocateConfig(*catalogue, weact_dense, {
            .board = &hw::kBoardWeactMiniStm32h723, .work_limit = 15'000,
        });
        REQUIRE(partial.has_value());
        CHECK(partial->status == AllocationStatus::Feasible);
        CHECK(partial->work_used <= 15'000);
        REQUIRE(partial->layouts.has_value());
        REQUIRE(partial->diagnostics.size() == 1);
        CHECK(partial->diagnostics[0].severity == AllocationDiagnosticSeverity::Warning);
    }
}

TEST_CASE("allocation SDK supports offline_link_pins, reset_defaults, and offline full-mode baselines")
{
    const auto catalogue = parsePlanningCatalogue(shipped().dump());
    REQUIRE(catalogue.has_value());

    SUBCASE("offline_link_pins reserves custom UART pins and validates preconditions")
    {
        auto config = fullConfig();
        config.instances->emplace("drive", motor(integer(10), integer(12), integer(0)));
        const auto conflicted = allocateConfig(*catalogue, config, {
            .board = &hw::kBoardEsp32s3Devkit,
            .offline_link_pins = UartLinkPins{10, 11},
        });
        REQUIRE(conflicted.has_value());
        CHECK(conflicted->status == AllocationStatus::Infeasible);
        REQUIRE(conflicted->diagnostics.size() == 1);
        CHECK(conflicted->diagnostics[0].resource.conflict == hw::ConflictKind::PinReserved);
        CHECK(conflicted->diagnostics[0].resource.pin == 10);

        const auto allowed = allocateConfig(*catalogue, config, {.board = &hw::kBoardEsp32s3Devkit});
        REQUIRE(allowed.has_value());
        CHECK(allowed->status == AllocationStatus::Optimal);

        const auto invalid_pair = allocateConfig(*catalogue, config, {
            .board = &hw::kBoardEsp32s3Devkit,
            .offline_link_pins = UartLinkPins{10, 10},
        });
        REQUIRE_FALSE(invalid_pair.has_value());
        CHECK(invalid_pair.error()[0].path == "planning.offline_link_pins");

        const auto usb_board = allocateConfig(*catalogue, config, {
            .board = &hw::kBoardWeactMiniStm32h723,
            .offline_link_pins = UartLinkPins{10, 11},
        });
        REQUIRE_FALSE(usb_board.has_value());
        CHECK(usb_board.error()[0].path == "planning.offline_link_pins");
    }

    SUBCASE("reset_defaults clears inherited params on declared entries in full and patch mode")
    {
        auto base = fullConfig();
        base.instances->emplace("kept", motor(integer(1), integer(2), integer(0)));
        auto edited = motor(integer(4), integer(5), integer(1));
        edited.params.emplace("pwm_freq_hz", integer(40'000));
        edited.params.emplace("invert", ConfigValue{true, {}});
        base.instances->emplace("edited", std::move(edited));

        DeviceConfig patch;
        patch.version = 1;
        patch.instances.emplace().emplace("edited", InstanceConfig{
            "actuator.pwm_dir", "control", {
                {"pwm_pin", textValue("auto")},
                {"dir_pin", integer(5)},
                {"unit", integer(1)},
            },
        });
        const auto patched = allocateConfig(*catalogue, patch, {
            .board = &hw::kBoardEsp32s3Devkit,
            .baseline = &base,
            .patch = true,
            .reset_defaults = true,
        });
        REQUIRE_MESSAGE(patched.has_value(), (patched ? "" : patched.error()[0].path + ": " + patched.error()[0].message));
        CHECK(patched->status == AllocationStatus::Optimal);
        REQUIRE(patched->layouts.has_value());
        // Inherited unlisted entry remains preserved in patch mode.
        CHECK(patched->layouts->effective.instances->contains("kept"));
        // Omitted params on declared edited instance did not inherit non-default baseline values.
        CHECK_FALSE(patched->layouts->effective.instances->at("edited").params.contains("pwm_freq_hz"));
        CHECK_FALSE(patched->layouts->effective.instances->at("edited").params.contains("invert"));
        // Prior wiring preference is still honored for explicit auto.
        CHECK(valueOf(patched->layouts->resolved, "edited", "pwm_pin") == 4);

        // Omitting a required pin on a declared entry under reset_defaults fails cleanly.
        patch.instances->at("edited").params.erase("dir_pin");
        const auto missing_pin = allocateConfig(*catalogue, patch, {
            .board = &hw::kBoardEsp32s3Devkit,
            .baseline = &base,
            .patch = true,
            .reset_defaults = true,
        });
        REQUIRE_FALSE(missing_pin.has_value());
        CHECK(missing_pin.error()[0].path == "instances.edited.params.dir_pin");
    }

    SUBCASE("offline full mode preserves matching preferences without keeping unlisted entries or mismatched priors")
    {
        auto base = fullConfig();
        base.instances->emplace("unlisted", motor(integer(1), integer(2), integer(0)));
        base.instances->emplace("reused", InstanceConfig{"actuator.servo_pwm", "control", {
            {"pwm_pin", integer(8)}, {"unit", integer(7)}, {"ledc_timer", integer(3)},
        }});
        base.instances->emplace("spi", InstanceConfig{"bus.spi", "control", {
            {"sclk", integer(10)}, {"mosi", integer(11)}, {"miso", integer(12)},
            {"unit", integer(2)}, {"cs0", integer(13)}, {"cs1", integer(14)}, {"boot0", ConfigValue{}},
        }});
        base.instances->emplace("aux_a", InstanceConfig{"link.aux", "control", {
            {"bus", textValue("spi")}, {"node_id", integer(0)}, {"nrst", ConfigValue{}},
        }});
        base.instances->emplace("aux_b", InstanceConfig{"link.aux", "control", {
            {"bus", textValue("spi")}, {"node_id", integer(1)}, {"nrst", ConfigValue{}},
        }});
        base.instances->emplace("remote_servo", InstanceConfig{"actuator.aux_servo_pwm", "control", {
            {"node", textValue("aux_a")}, {"pwm_pin", integer(46)}, {"unit", integer(5)}, {"ledc_timer", integer(2)},
        }});

        auto desired = fullConfig();
        // Type changed from actuator.servo_pwm to actuator.pwm_dir: must not inherit GPIO8/unit7.
        desired.instances->emplace("reused", motor(integer(8), integer(9), textValue("auto")));
        // Moved from aux_a to aux_b: must not prefer GPIO46 (strap) from prior node!
        desired.instances->emplace("spi", base.instances->at("spi"));
        desired.instances->emplace("aux_a", base.instances->at("aux_a"));
        desired.instances->emplace("aux_b", base.instances->at("aux_b"));
        desired.instances->emplace("remote_servo", InstanceConfig{"actuator.aux_servo_pwm", "control", {
            {"node", textValue("aux_b")}, {"pwm_pin", textValue("auto")},
            {"unit", textValue("auto")}, {"ledc_timer", textValue("auto")},
        }});
        const auto res = allocateConfig(*catalogue, desired, {
            .board = &hw::kBoardEsp32s3Devkit,
            .aux_boards = {
                {"aux_a", {&hw::kBoardEsp32s3AuxDevkitSpi, false}},
                {"aux_b", {&hw::kBoardEsp32s3AuxDevkitSpi, false}},
            },
            .baseline = &base,
            .patch = false,
        });
        REQUIRE_MESSAGE(res.has_value(), (res ? "" : res.error()[0].path + ": " + res.error()[0].message));
        CHECK(res->status == AllocationStatus::Optimal);
        REQUIRE(res->layouts.has_value());
        CHECK_FALSE(res->layouts->effective.instances->contains("unlisted"));
        CHECK(valueOf(res->layouts->resolved, "reused", "unit") == 0); // 7 is invalid for MCPWM -> fresh auto picks 0.
        CHECK(valueOf(res->layouts->resolved, "remote_servo", "pwm_pin") != 46); // Did not carry strap prior from aux_a.
    }

    SUBCASE("input errors for invalid auto fields and auto unit without an active pin")
    {
        auto bad_field = fullConfig();
        bad_field.instances->emplace("drive", InstanceConfig{"actuator.pwm_dir", "control", {
            {"pwm_pin", integer(4)}, {"dir_pin", integer(5)}, {"unit", integer(0)},
            {"pwm_freq_hz", textValue("auto")},
        }});
        const auto rejected = allocateConfig(*catalogue, bad_field, {.board = &hw::kBoardEsp32s3Devkit});
        REQUIRE_FALSE(rejected.has_value());
        CHECK(rejected.error()[0].path == "instances.drive.params.pwm_freq_hz");

        // Make a custom catalogue copy where actuator.servo_pwm's pwm_pin is optional.
        auto opt_json = shipped();
        typeNamed(opt_json, "actuator.servo_pwm")["pins"][0]["required"] = false;
        const auto opt_cat = parsePlanningCatalogue(opt_json.dump());
        REQUIRE(opt_cat.has_value());
        auto null_pin_cfg = fullConfig();
        null_pin_cfg.instances->emplace("servo", InstanceConfig{"actuator.servo_pwm", "control", {
            {"pwm_pin", ConfigValue{}}, {"unit", textValue("auto")}, {"ledc_timer", ConfigValue{}},
        }});
        const auto unit_err = allocateConfig(*opt_cat, null_pin_cfg, {.board = &hw::kBoardEsp32s3Devkit});
        REQUIRE_FALSE(unit_err.has_value());
        CHECK(unit_err.error()[0].path == "instances.servo.params.unit");
        CHECK(unit_err.error()[0].message == "cannot allocate a unit without a pin using it");
    }
}
