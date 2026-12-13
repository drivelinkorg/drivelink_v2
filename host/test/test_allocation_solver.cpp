#include "allocation_solver.hpp"
#include "doctest.h"

#include <algorithm>
#include <set>

namespace
{
using namespace drivelink;
using namespace drivelink::detail;
namespace hw = hwcaps;
using Fn = hw::PinFunction;

AllocationField fixed(uint8_t value, std::string path)
{
    return {value, false, {}, 0, hw::kNoPin, std::move(path)};
}

AllocationField automatic(std::string path, std::optional<uint8_t> before = {})
{
    return {hw::kNoPin, true, before, 0, hw::kNoPin, std::move(path)};
}

PlanningPinNeed need(uint16_t id, Fn fn, uint8_t group = 0, uint16_t unit = hw::kNoParamId,
                     uint16_t sub = hw::kNoParamId)
{
    return {id, fn, group, unit, sub, true, {}};
}

AllocationInstance servo(std::string label, AllocationField pin, AllocationField unit,
                         AllocationField timer, uint32_t hz)
{
    return {std::move(label), {need(1, Fn::ServoPwm, 0, 2, 3)},
            {{1, std::move(pin)}, {2, std::move(unit)}, {3, std::move(timer)}}, 4, hz};
}

// Independent enumeration of every pin, unit and timer assignment on a small
// matrix board. The checker is shared as the legality oracle, while choices
// and the cost are independent of the solver's domains and pruning.
using Assignment = std::array<uint8_t, 6>;
using Score = std::array<int, 4>;

std::optional<Score> score(const hw::Board &board, const Assignment &a, uint32_t second_hz)
{
    const hw::PinClaimRequest first{a[0], Fn::ServoPwm, 0, hw::PeripheralKind::Ledc, a[1], a[2], 50};
    const hw::PinClaimRequest second{a[3], Fn::ServoPwm, 0, hw::PeripheralKind::Ledc, a[4], a[5], second_hz};
    const std::array requests{hw::InstanceRequest{0, {&first, 1}}, hw::InstanceRequest{1, {&second, 1}}};
    std::array<hw::CheckResult, 2> checked;
    if (hw::checkLayout(board, requests, checked, {.require_explicit_units = true})) { return {}; }
    return Score{(a[0] != 1) + (a[3] != 2), (a[1] != 1) + (a[4] != 1) + (a[2] != 0) + (a[5] != 0),
                 a[2] == a[5] ? 1 : 2, 2};
}

std::optional<Score> exhaustive(const hw::Board &board, uint32_t second_hz)
{
    constexpr std::array<uint8_t, 3> pins{1, 2, 3};
    constexpr std::array<uint8_t, 2> units{0, 1};
    std::optional<Score> best;
    for (const auto p : pins)
    for (const auto u : units)
    for (const auto t : units)
    for (const auto q : pins)
    for (const auto v : units)
    for (const auto s : units)
    {
        const auto candidate = score(board, {p, u, t, q, v, s}, second_hz);
        if (candidate && (!best || *candidate < *best)) { best = candidate; }
    }
    return best;
}

Assignment assignments(const AllocationDomain &domain)
{
    Assignment result{};
    size_t i = 0;
    for (const auto &instance : domain.instances)
    {
        for (const auto &[_, field] : instance.fields) { result[i++] = field.value; }
    }
    return result;
}

AllocationDomain mixedLayout(const hw::Board &board, bool large)
{
    AllocationDomain domain{board, {}, {}, {}};
    const auto add = [&](std::string label, std::initializer_list<Fn> roles, bool grouped) {
        AllocationInstance instance;
        instance.label = std::move(label);
        uint16_t id = 1;
        for (const auto role : roles)
        {
            instance.pins.push_back(need(id, role, grouped ? 1 : 0,
                                        hw::isPeripheralFunction(role) ? 10 : hw::kNoParamId));
            instance.fields.emplace(id++, automatic(instance.label + ".pin"));
        }
        instance.fields.emplace(10, automatic(instance.label + ".unit"));
        if (*roles.begin() == Fn::MotorPwm)
        {
            instance.frequency_param = 20;
            instance.frequency_hz = 20'000;
        }
        domain.instances.push_back(std::move(instance));
    };
    for (int i = 0; i < (large ? 4 : 2); ++i)
    {
        const auto label = "servo" + std::to_string(i);
        const auto timer = label + ".timer";
        domain.instances.push_back(servo(label, automatic(label + ".pin"), automatic(label + ".unit"),
            board.mcu->gpio_matrix ? automatic(timer) : fixed(hw::kNoUnit, timer), i < 2 ? 50 : 100));
    }
    for (int i = 0; i < (large ? 2 : 1); ++i)
    {
        add("motor" + std::to_string(i), {Fn::MotorPwm, Fn::GpioOut}, false);
    }
    add("encoder", {Fn::EncoderA, Fn::EncoderB}, true);
    if (large)
    {
        add("spi", {Fn::SpiSclk, Fn::SpiMosi, Fn::SpiMiso, Fn::SpiCs, Fn::SpiCs}, true);
        add("i2c", {Fn::I2cSda, Fn::I2cScl}, true);
    }
    return domain;
}
} // namespace

TEST_CASE("allocation matches an independent exhaustive oracle and distinguishes budget outcomes")
{
    constexpr std::array pins{hw::PinDesc{1}, hw::PinDesc{2}, hw::PinDesc{3}};
    constexpr std::array pools{hw::PeripheralPool{hw::PeripheralKind::Ledc, 0, 2, 0, 2}};
    const hw::Mcu mcu{.gpio_matrix = true, .pins = pins, .pools = pools};
    const hw::Board board{.mcu = &mcu};
    uint32_t second_hz = 50;
    SUBCASE("equal frequencies share") {}
    SUBCASE("different frequencies split") { second_hz = 100; }
    const AllocationDomain original{board, {}, {}, {
        servo("a", automatic("a.pin", 1), automatic("a.unit", 1), automatic("a.timer", 0), 50),
        servo("b", automatic("b.pin", 2), automatic("b.unit", 1), automatic("b.timer", 0), second_hz),
    }};
    constexpr size_t limit = 10'000;
    auto complete = original;
    AllocationBudget ample{limit};
    REQUIRE(solveAllocationDomain(complete, ample).status == AllocationStatus::Optimal);
    const auto found = assignments(complete);
    REQUIRE(score(board, found, second_hz).has_value());
    CHECK(score(board, found, second_hz) == exhaustive(board, second_hz));

    auto repeat = original;
    AllocationBudget same{limit};
    CHECK(solveAllocationDomain(repeat, same).status == AllocationStatus::Optimal);
    CHECK(assignments(repeat) == found);
    CHECK(same.remaining == ample.remaining);

    auto limited = original;
    AllocationBudget zero{0};
    CHECK(solveAllocationDomain(limited, zero).status == AllocationStatus::Exhausted);
    bool found_feasible = false;
    for (size_t work = 1; work < limit - ample.remaining; ++work)
    {
        limited.instances = original.instances;
        AllocationBudget cap{work};
        if (solveAllocationDomain(limited, cap).status != AllocationStatus::Feasible) { continue; }
        CHECK(score(board, assignments(limited), second_hz).has_value());
        found_feasible = true;
        break;
    }
    CHECK(found_feasible);

    auto impossible = original;
    impossible.instances[0].fields.at(1) = fixed(2, "a.pin");
    impossible.instances[1].fields.at(1) = fixed(2, "b.pin");
    AllocationBudget proof{limit};
    const auto failed = solveAllocationDomain(impossible, proof);
    REQUIRE(failed.status == AllocationStatus::Infeasible);
    REQUIRE(failed.diagnostic.has_value());
    CHECK(failed.diagnostic->resource.conflict == hw::ConflictKind::PinConflict);
    CHECK(failed.diagnostic->path == "b.pin");
    CHECK(failed.diagnostic->competing_path == "a.pin");
}

TEST_CASE("allocation rematches pins when one GPIO role has fewer eligible choices")
{
    constexpr std::array pins{
        hw::PinDesc{1}, hw::PinDesc{2, "input", hw::pin_flag::kInputOnly}, hw::PinDesc{3},
    };
    const hw::Mcu mcu{.gpio_matrix = true, .pins = pins};
    const hw::Board board{.mcu = &mcu};
    AllocationDomain domain{board, {}, {}, {
        {"reader", {need(1, Fn::GpioIn)}, {{1, automatic("reader.pin", 1)}}},
        {"writer", {need(1, Fn::GpioOut)}, {{1, automatic("writer.pin", 1)}}},
    }};
    domain.reserved.insert(3);
    AllocationBudget budget{1'000};
    REQUIRE(solveAllocationDomain(domain, budget).status == AllocationStatus::Optimal);
    CHECK(domain.instances[0].fields.at(1).value == 2);
    CHECK(domain.instances[1].fields.at(1).value == 1);
}

TEST_CASE("allocation respects alternate function groups and WeAct timer reservations")
{
    AllocationDomain domain{hw::kBoardWeactMiniStm32h723, {}, {}, {}};
    domain.instances.push_back({"encoder", {need(1, Fn::EncoderA, 1, 3), need(2, Fn::EncoderB, 1, 3)},
        {{1, fixed(hw::stm32Pin('A', 6), "encoder.a")}, {2, automatic("encoder.b", hw::stm32Pin('A', 7))},
         {3, automatic("encoder.unit")}}});
    domain.instances.push_back(servo("servo", fixed(hw::stm32Pin('A', 0), "servo.pin"),
                                    automatic("servo.unit", 5), fixed(hw::kNoUnit, "servo.timer"), 50));
    AllocationBudget budget{20'000};
    REQUIRE(solveAllocationDomain(domain, budget).status == AllocationStatus::Optimal);
    CHECK(domain.instances[0].fields.at(2).value == hw::stm32Pin('A', 7));
    CHECK(domain.instances[0].fields.at(3).value == 3);
    CHECK(domain.instances[1].fields.at(2).value == 2);
}

TEST_CASE("allocation avoids the S3 SPI pin permutation and respects chip select capacity")
{
    AllocationDomain domain{hw::kBoardEsp32s3Devkit, {}, {}, {}};
    AllocationInstance spi;
    spi.label = "spi";
    const std::array functions{Fn::SpiSclk, Fn::SpiMosi, Fn::SpiMiso, Fn::SpiCs, Fn::SpiCs, Fn::SpiCs, Fn::SpiCs};
    for (uint16_t i = 0; i < functions.size(); ++i)
    {
        spi.pins.push_back(need(i, functions[i], 1, 8));
        spi.fields.emplace(i, automatic("spi.pin" + std::to_string(i)));
    }
    spi.fields.emplace(8, automatic("spi.unit", 3));
    domain.instances.push_back(std::move(spi));
    AllocationBudget budget{5'000};
    REQUIRE(solveAllocationDomain(domain, budget).status == AllocationStatus::Optimal);
    CHECK(domain.instances[0].fields.at(8).value == 2);
    std::set<uint8_t> pins;
    for (uint16_t i = 0; i < functions.size(); ++i)
    {
        CHECK(pins.insert(domain.instances[0].fields.at(i).value).second);
    }
}

TEST_CASE("allocation solves representative mixed layouts within the default budget")
{
    const auto *board = &hw::kBoardEsp32s3Devkit;
    SUBCASE("S3 main with both buses") {}
    SUBCASE("WeAct alternate function groups") { board = &hw::kBoardWeactMiniStm32h723; }
    SUBCASE("SPI aux overlay") { board = &hw::kBoardEsp32s3AuxDevkitSpi; }
    SUBCASE("I2C aux overlay") { board = &hw::kBoardEsp32s3AuxDevkitI2c; }
    auto domain = mixedLayout(*board, board == &hw::kBoardEsp32s3Devkit);
    AllocationBudget budget{kDefaultAllocationWorkLimit};
    CHECK(solveAllocationDomain(domain, budget).status == AllocationStatus::Optimal);
}
