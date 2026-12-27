#include "allocation_solver.hpp"
#include "doctest.h"

#include <algorithm>
#include <array>
#include <optional>
#include <set>
#include <vector>

namespace
{
using namespace drivelink;
using namespace drivelink::detail;
namespace hw = hwcaps;
using Fn = hw::PinFunction;

int expectedPinPenalty(const hw::Board &board, uint8_t pin)
{
    const auto *desc = hw::findPin(*board.mcu, pin);
    if (!desc) { return 0; }
    const auto flags = hw::pinFlags(board, pin);
    int score = static_cast<int>(desc->alt_funcs.size());
    if ((flags & hw::pin_flag::kInputOnly) == 0) { score += 1; }
    if ((flags & hw::pin_flag::kBoardUsed) != 0) { score += 64; }
    if ((flags & (hw::pin_flag::kStrap | hw::pin_flag::kUnsafeAtReset)) != 0) { score += 1024; }
    return score;
}

AllocationField fixed(uint8_t value, std::string path)
{
    return {value, false, {}, 0, hw::kNoPin, std::move(path)};
}

AllocationField automatic(std::string path, std::optional<uint8_t> before = {},
                          uint8_t min = 0, uint8_t max = hw::kNoPin)
{
    return {hw::kNoPin, true, before, min, max, std::move(path)};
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

AllocationInstance encoder(std::string label, AllocationField a, AllocationField b, AllocationField unit)
{
    return {std::move(label),
            {need(1, Fn::EncoderA, 1, 3), need(2, Fn::EncoderB, 1, 3)},
            {{1, std::move(a)}, {2, std::move(b)}, {3, std::move(unit)}},
            hw::kNoParamId, 0};
}

void verifyLayoutWithChecker(const AllocationDomain &domain)
{
    std::array<std::array<hw::PinClaimRequest, hw::kMaxPinsPerInstance>, hw::kMaxInstances> claim_bufs{};
    std::vector<hw::InstanceRequest> requests;
    std::set<uint8_t> pins;
    for (size_t i = 0; i < domain.instances.size(); ++i)
    {
        const auto &inst = domain.instances[i];
        const auto count = hw::claimsFor(std::span{inst.pins}, inst.frequency_param,
            [&](uint16_t id) -> uint32_t {
                if (id == inst.frequency_param) { return inst.frequency_hz; }
                return inst.fields.at(id).value;
            }, claim_bufs[i]);
        REQUIRE(count == inst.pins.size());
        for (size_t j = 0; j < count; ++j)
        {
            const uint8_t p = claim_bufs[i][j].pin;
            CHECK(p != hw::kNoPin);
            CHECK(pins.insert(p).second);
        }
        requests.push_back({static_cast<uint8_t>(i), std::span{claim_bufs[i]}.first(count)});
    }
    std::vector<hw::CheckResult> checked(requests.size());
    hw::LayoutChecker checker;
    const size_t failed = hw::checkLayout(
        checker, domain.board, requests, checked, {.extra_reserved_pins = domain.reserved, .require_explicit_units = true});
    CHECK(failed == 0);
}

// Matrix LEDC exhaustive oracle.
using Assignment = std::array<uint8_t, 6>;
using Score = std::array<int, 4>;

std::optional<Score> score(const hw::Board &board, const Assignment &a, uint32_t second_hz)
{
    const hw::PinClaimRequest first{a[0], Fn::ServoPwm, 0, hw::PeripheralKind::Ledc, a[1], a[2], 50};
    const hw::PinClaimRequest second{a[3], Fn::ServoPwm, 0, hw::PeripheralKind::Ledc, a[4], a[5], second_hz};
    const std::array requests{hw::InstanceRequest{0, {&first, 1}}, hw::InstanceRequest{1, {&second, 1}}};
    std::array<hw::CheckResult, 2> checked;
    hw::LayoutChecker checker;
    if (hw::checkLayout(checker, board, requests, checked, {.require_explicit_units = true})) { return {}; }
    return Score{(a[0] != 1) + (a[3] != 2), (a[1] != 1) + (a[4] != 1) + (a[2] != 0) + (a[5] != 0),
                 a[2] == a[5] ? 1 : 2,
                 expectedPinPenalty(board, a[0]) + expectedPinPenalty(board, a[3])};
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

// WeAct fixed-AF exhaustive oracle over PA0..PA6 with reserved TIM5.
using WeActAssignment = std::array<uint8_t, 7>; // enc.a, enc.b, enc.unit, s0.pin, s0.unit, s1.pin, s1.unit

std::optional<Score> scoreWeAct(const WeActAssignment &a, uint32_t second_hz)
{
    const std::array enc_claims{
        hw::PinClaimRequest{a[0], Fn::EncoderA, 1, hw::PeripheralKind::Timer, a[2], hw::kNoUnit, 0},
        hw::PinClaimRequest{a[1], Fn::EncoderB, 1, hw::PeripheralKind::Timer, a[2], hw::kNoUnit, 0},
    };
    const hw::PinClaimRequest s0{a[3], Fn::ServoPwm, 0, hw::PeripheralKind::Timer, a[4], hw::kNoUnit, 50};
    const hw::PinClaimRequest s1{a[5], Fn::ServoPwm, 0, hw::PeripheralKind::Timer, a[6], hw::kNoUnit, second_hz};
    const std::array requests{
        hw::InstanceRequest{0, enc_claims},
        hw::InstanceRequest{1, {&s0, 1}},
        hw::InstanceRequest{2, {&s1, 1}},
    };
    std::array<hw::CheckResult, 3> checked;
    hw::LayoutChecker checker;
    if (hw::checkLayout(checker, hw::kBoardWeactMiniStm32h723, requests, checked, {.require_explicit_units = true}))
    {
        return {};
    }
    const auto &board = hw::kBoardWeactMiniStm32h723;
    return Score{
        (a[0] != hw::stm32Pin('A', 0)) + (a[1] != hw::stm32Pin('A', 1)) + (a[3] != hw::stm32Pin('A', 2)),
        (a[2] != 2) + (a[4] != 2),
        a[4] == a[6] ? 1 : 2,
        expectedPinPenalty(board, a[0]) + expectedPinPenalty(board, a[1]) +
            expectedPinPenalty(board, a[3]) + expectedPinPenalty(board, a[5]),
    };
}

std::optional<Score> exhaustiveWeAct(uint32_t second_hz)
{
    const std::array<uint8_t, 7> pins{
        hw::stm32Pin('A', 0), hw::stm32Pin('A', 1), hw::stm32Pin('A', 2), hw::stm32Pin('A', 3),
        hw::stm32Pin('A', 4), hw::stm32Pin('A', 5), hw::stm32Pin('A', 6),
    };
    constexpr std::array<uint8_t, 4> enc_units{2, 3, 5, 15};
    constexpr std::array<uint8_t, 5> servo_units{2, 3, 5, 13, 15};
    std::optional<Score> best;
    for (const auto ea : pins)
    for (const auto eb : pins)
    {
        if (ea == eb) { continue; }
        for (const auto eu : enc_units)
        {
            const std::array enc_claims{
                hw::PinClaimRequest{ea, Fn::EncoderA, 1, hw::PeripheralKind::Timer, eu, hw::kNoUnit, 0},
                hw::PinClaimRequest{eb, Fn::EncoderB, 1, hw::PeripheralKind::Timer, eu, hw::kNoUnit, 0},
            };
            if (!hw::checkInstance(hw::kBoardWeactMiniStm32h723, {0, enc_claims}, {.require_explicit_units = true}).ok())
            {
                continue;
            }
            for (const auto s0p : pins)
            for (const auto s0u : servo_units)
            for (const auto s1p : pins)
            for (const auto s1u : servo_units)
            {
                const auto candidate = scoreWeAct({ea, eb, eu, s0p, s0u, s1p, s1u}, second_hz);
                if (candidate && (!best || *candidate < *best)) { best = candidate; }
            }
        }
    }
    return best;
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
            instance.fields.emplace(id, automatic(instance.label + ".pin" + std::to_string(id)));
            ++id;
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

AllocationInstance spiBus(std::string label, size_t cs_count, AllocationField unit)
{
    AllocationInstance spi;
    spi.label = std::move(label);
    std::vector<Fn> functions{Fn::SpiSclk, Fn::SpiMosi, Fn::SpiMiso};
    functions.insert(functions.end(), cs_count, Fn::SpiCs);
    for (uint16_t i = 0; i < functions.size(); ++i)
    {
        spi.pins.push_back(need(i, functions[i], 1, 20));
        spi.fields.emplace(i, automatic(spi.label + ".pin" + std::to_string(i)));
    }
    spi.fields.emplace(20, std::move(unit));
    return spi;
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
    AllocationBudget zero_auto{0};
    const auto zero_outcome = solveAllocationDomain(limited, zero_auto);
    CHECK(zero_outcome.status == AllocationStatus::Exhausted);
    REQUIRE(zero_outcome.diagnostic.has_value());
    CHECK(zero_outcome.diagnostic->severity == AllocationDiagnosticSeverity::Error);
    CHECK(limited.instances[0].fields.at(1).value == hw::kNoPin);

    bool found_feasible = false;
    for (size_t work = 1; work < limit - ample.remaining; ++work)
    {
        limited.instances = original.instances;
        AllocationBudget cap{work};
        const auto res = solveAllocationDomain(limited, cap);
        if (res.status != AllocationStatus::Feasible) { continue; }
        REQUIRE(res.diagnostic.has_value());
        CHECK(res.diagnostic->severity == AllocationDiagnosticSeverity::Warning);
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
    CHECK(failed.diagnostic->severity == AllocationDiagnosticSeverity::Error);
    CHECK(failed.diagnostic->resource.conflict == hw::ConflictKind::PinConflict);
    CHECK(failed.diagnostic->path == "b.pin");
    CHECK(failed.diagnostic->competing_path == "a.pin");
    CHECK(impossible.instances[0].fields.at(2).value == hw::kNoPin);
    CHECK(impossible.instances[1].fields.at(2).value == hw::kNoPin);
}

TEST_CASE("allocation matches an exhaustive oracle on WeAct fixed-AF timers and S3 SPI CS limits")
{
    SUBCASE("WeAct fixed-AF encoder and shared servos")
    {
        uint32_t second_hz = 50;
        SUBCASE("equal frequencies share timer") {}
        SUBCASE("different frequencies split timer") { second_hz = 100; }
        AllocationDomain domain{hw::kBoardWeactMiniStm32h723, {}, {}, {
            encoder("enc", automatic("enc.a", hw::stm32Pin('A', 0), 0x00, 0x06),
                    automatic("enc.b", hw::stm32Pin('A', 1), 0x00, 0x06), automatic("enc.unit", 2)),
            servo("s0", automatic("s0.pin", hw::stm32Pin('A', 2), 0x00, 0x06),
                  automatic("s0.unit", 2), fixed(hw::kNoUnit, "s0.timer"), 50),
            servo("s1", automatic("s1.pin", {}, 0x00, 0x06),
                  automatic("s1.unit"), fixed(hw::kNoUnit, "s1.timer"), second_hz),
        }};
        AllocationBudget budget{200'000};
        REQUIRE(solveAllocationDomain(domain, budget).status == AllocationStatus::Optimal);
        const WeActAssignment actual{
            domain.instances[0].fields.at(1).value,
            domain.instances[0].fields.at(2).value,
            domain.instances[0].fields.at(3).value,
            domain.instances[1].fields.at(1).value,
            domain.instances[1].fields.at(2).value,
            domain.instances[2].fields.at(1).value,
            domain.instances[2].fields.at(2).value,
        };
        const auto got = scoreWeAct(actual, second_hz);
        REQUIRE(got.has_value());
        CHECK(got == exhaustiveWeAct(second_hz));
    }

    SUBCASE("S3 SPI CS limits exhaustive oracle")
    {
        // Prefer SPI3 (unit 3, cap 3) on the 4-CS bus so moving the 4-CS bus
        // to SPI2 (unit 2, cap 6) is required despite the preference.
        AllocationDomain domain{hw::kBoardEsp32s3Devkit, {}, {}, {
            spiBus("small", 2, automatic("small.unit", 2)),
            spiBus("large", 4, automatic("large.unit", 3)),
        }};
        AllocationBudget budget{50'000};
        REQUIRE(solveAllocationDomain(domain, budget).status == AllocationStatus::Optimal);
        const uint8_t u0 = domain.instances[0].fields.at(20).value;
        const uint8_t u1 = domain.instances[1].fields.at(20).value;
        // Independent check over the 2x2 unit pairs {2,3}x{2,3}.
        int best_pref = 100;
        for (const uint8_t c0 : {uint8_t{2}, uint8_t{3}})
        for (const uint8_t c1 : {uint8_t{2}, uint8_t{3}})
        {
            if (c0 == c1) { continue; }
            if ((c1 == 3) /* 4 CS exceeds limit 3 */) { continue; }
            const int pref = (c0 != 2) + (c1 != 3);
            if (pref < best_pref) { best_pref = pref; }
        }
        CHECK(((u0 != u1) && u1 == 2));
        CHECK(((u0 != 2) + (u1 != 3)) == best_pref);
        verifyLayoutWithChecker(domain);
    }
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

TEST_CASE("allocation avoids strap and reset-unsafe pins for automatic input roles")
{
    const auto isStrap = [](uint8_t pin) {
        return pin == 0 || pin == 3 || pin == 45 || pin == 46;
    };

    for (const auto *board : {&hw::kBoardEsp32s3Devkit, &hw::kBoardEsp32s3AuxDevkitSpi, &hw::kBoardEsp32s3AuxDevkitI2c})
    {
        AllocationDomain domain{*board, {}, {}, {
            encoder("enc", automatic("enc.a"), automatic("enc.b"), automatic("enc.unit")),
            {"input", {need(1, Fn::GpioIn)}, {{1, automatic("input.pin")}}},
        }};
        AllocationBudget budget{50'000};
        REQUIRE(solveAllocationDomain(domain, budget).status == AllocationStatus::Optimal);
        const uint8_t pa = domain.instances[0].fields.at(1).value;
        const uint8_t pb = domain.instances[0].fields.at(2).value;
        const uint8_t pi = domain.instances[1].fields.at(1).value;
        CHECK_FALSE(isStrap(pa));
        CHECK_FALSE(isStrap(pb));
        CHECK_FALSE(isStrap(pi));
        CHECK(pa != 38);
        CHECK(pa != 48);
        CHECK(pi != 38);
        CHECK(pi != 48);
        verifyLayoutWithChecker(domain);
    }

    SUBCASE("WeAct avoids reset-unsafe PA15 for automatic inputs")
    {
        AllocationDomain domain{hw::kBoardWeactMiniStm32h723, {}, {}, {
            encoder("enc", automatic("enc.a"), automatic("enc.b"), automatic("enc.unit")),
            {"input", {need(1, Fn::GpioIn)}, {{1, automatic("input.pin")}}},
        }};
        AllocationBudget budget{100'000};
        REQUIRE(solveAllocationDomain(domain, budget).status == AllocationStatus::Optimal);
        CHECK(domain.instances[0].fields.at(1).value != hw::stm32Pin('A', 15));
        CHECK(domain.instances[0].fields.at(2).value != hw::stm32Pin('A', 15));
        CHECK(domain.instances[1].fields.at(1).value != hw::stm32Pin('A', 15));
        verifyLayoutWithChecker(domain);
    }

    SUBCASE("explicitly preferred strap input still remains legal per hwcaps")
    {
        AllocationDomain domain{hw::kBoardEsp32s3Devkit, {}, {}, {
            {"btn", {need(1, Fn::GpioIn)}, {{1, automatic("btn.pin", 0)}}},
        }};
        AllocationBudget budget{5'000};
        REQUIRE(solveAllocationDomain(domain, budget).status == AllocationStatus::Optimal);
        CHECK(domain.instances[0].fields.at(1).value == 0);
    }
}

TEST_CASE("allocation proves infeasibility immediately on over-subscribed pools")
{
    SUBCASE("9 servos on S3 exceed 8 LEDC channels")
    {
        AllocationDomain domain{hw::kBoardEsp32s3Devkit, {}, {}, {}};
        for (int i = 0; i < 9; ++i)
        {
            const auto name = "s" + std::to_string(i);
            domain.instances.push_back(servo(name, automatic(name + ".pin"), automatic(name + ".unit"),
                                             automatic(name + ".timer"), 50));
        }
        AllocationBudget budget{kDefaultAllocationWorkLimit};
        const auto res = solveAllocationDomain(domain, budget);
        REQUIRE(res.status == AllocationStatus::Infeasible);
        REQUIRE(res.diagnostic.has_value());
        CHECK(res.diagnostic->resource.conflict == hw::ConflictKind::PoolExhausted);
        CHECK(res.diagnostic->message.find("LEDC") != std::string::npos);
        CHECK(domain.instances[0].fields.at(1).value == hw::kNoPin);
    }

    SUBCASE("5 servos at 5 frequencies on S3 exceed 4 LEDC timers")
    {
        AllocationDomain domain{hw::kBoardEsp32s3Devkit, {}, {}, {}};
        for (int i = 0; i < 5; ++i)
        {
            const auto name = "s" + std::to_string(i);
            domain.instances.push_back(servo(name, automatic(name + ".pin"), automatic(name + ".unit"),
                                             automatic(name + ".timer"), static_cast<uint32_t>(50 + i * 10)));
        }
        AllocationBudget budget{kDefaultAllocationWorkLimit};
        const auto res = solveAllocationDomain(domain, budget);
        REQUIRE(res.status == AllocationStatus::Infeasible);
        REQUIRE(res.diagnostic.has_value());
        CHECK(res.diagnostic->resource.conflict == hw::ConflictKind::FrequencyConflict);
        CHECK(res.diagnostic->message.find("LEDC") != std::string::npos);
    }

    SUBCASE("5 encoders on S3 exceed 4 PCNT units without blaming encoder pairs")
    {
        AllocationDomain domain{hw::kBoardEsp32s3Devkit, {}, {}, {}};
        for (int i = 0; i < 5; ++i)
        {
            const auto name = "enc" + std::to_string(i);
            domain.instances.push_back(encoder(name, automatic(name + ".a"), automatic(name + ".b"),
                                               automatic(name + ".unit")));
        }
        AllocationBudget budget{kDefaultAllocationWorkLimit};
        const auto res = solveAllocationDomain(domain, budget);
        REQUIRE(res.status == AllocationStatus::Infeasible);
        REQUIRE(res.diagnostic.has_value());
        CHECK(res.diagnostic->resource.conflict == hw::ConflictKind::PoolExhausted);
        CHECK(res.diagnostic->competing_path.empty());
        CHECK(res.diagnostic->message.find("PCNT") != std::string::npos);
    }

    SUBCASE("6 and 8 encoders on WeAct exceed 5 usable encoder timers")
    {
        for (const int count : {6, 8})
        {
            AllocationDomain domain{hw::kBoardWeactMiniStm32h723, {}, {}, {}};
            for (int i = 0; i < count; ++i)
            {
                const auto name = "enc" + std::to_string(i);
                domain.instances.push_back(encoder(name, automatic(name + ".a"), automatic(name + ".b"),
                                                   automatic(name + ".unit")));
            }
            AllocationBudget budget{kDefaultAllocationWorkLimit};
            const auto res = solveAllocationDomain(domain, budget);
            REQUIRE(res.status == AllocationStatus::Infeasible);
            REQUIRE(res.diagnostic.has_value());
            CHECK(res.diagnostic->resource.conflict == hw::ConflictKind::PoolExhausted);
            CHECK(res.diagnostic->message.find("Timer") != std::string::npos);
        }
    }

    SUBCASE("two 4-CS SPI buses on S3 exceed SPI unit CS capacities")
    {
        AllocationDomain domain{hw::kBoardEsp32s3Devkit, {}, {}, {
            spiBus("spi0", 4, automatic("spi0.unit")),
            spiBus("spi1", 4, automatic("spi1.unit")),
        }};
        AllocationBudget budget{kDefaultAllocationWorkLimit};
        const auto res = solveAllocationDomain(domain, budget);
        REQUIRE(res.status == AllocationStatus::Infeasible);
        REQUIRE(res.diagnostic.has_value());
        CHECK(res.diagnostic->resource.conflict == hw::ConflictKind::CsLimit);
        CHECK(res.diagnostic->message.find("SPI") != std::string::npos);
    }
}

TEST_CASE("allocation diagnostics blame exact conflicting unit, frequency, or channel fields")
{
    SUBCASE("fixed PCNT unit busy names unit fields")
    {
        AllocationDomain domain{hw::kBoardEsp32s3Devkit, {}, {}, {
            encoder("enc0", fixed(4, "enc0.a"), fixed(5, "enc0.b"), fixed(0, "enc0.unit")),
            encoder("enc1", fixed(6, "enc1.a"), fixed(7, "enc1.b"), fixed(0, "enc1.unit")),
        }};
        AllocationBudget budget{0};
        const auto res = solveAllocationDomain(domain, budget);
        REQUIRE(res.status == AllocationStatus::Infeasible);
        REQUIRE(res.diagnostic.has_value());
        CHECK(res.diagnostic->resource.conflict == hw::ConflictKind::UnitBusy);
        CHECK(res.diagnostic->path == "enc1.unit");
        CHECK(res.diagnostic->competing_path == "enc0.unit");
    }

    SUBCASE("fixed LEDC frequency conflict names timer fields")
    {
        AllocationDomain domain{hw::kBoardEsp32s3Devkit, {}, {}, {
            servo("s0", fixed(4, "s0.pin"), fixed(0, "s0.unit"), fixed(0, "s0.timer"), 50),
            servo("s1", fixed(5, "s1.pin"), fixed(1, "s1.unit"), fixed(0, "s1.timer"), 100),
        }};
        AllocationBudget budget{0};
        const auto res = solveAllocationDomain(domain, budget);
        REQUIRE(res.status == AllocationStatus::Infeasible);
        REQUIRE(res.diagnostic.has_value());
        CHECK(res.diagnostic->resource.conflict == hw::ConflictKind::FrequencyConflict);
        CHECK(res.diagnostic->path == "s1.timer");
        CHECK(res.diagnostic->competing_path == "s0.timer");
    }

    SUBCASE("fixed WeAct shared timer frequency conflict names unit fields")
    {
        AllocationDomain domain{hw::kBoardWeactMiniStm32h723, {}, {}, {
            servo("s0", fixed(hw::stm32Pin('A', 0), "s0.pin"), fixed(2, "s0.unit"), fixed(hw::kNoUnit, "s0.timer"), 50),
            servo("s1", fixed(hw::stm32Pin('A', 1), "s1.pin"), fixed(2, "s1.unit"), fixed(hw::kNoUnit, "s1.timer"), 100),
        }};
        AllocationBudget budget{0};
        const auto res = solveAllocationDomain(domain, budget);
        REQUIRE(res.status == AllocationStatus::Infeasible);
        REQUIRE(res.diagnostic.has_value());
        CHECK(res.diagnostic->resource.conflict == hw::ConflictKind::FrequencyConflict);
        CHECK(res.diagnostic->path == "s1.unit");
        CHECK(res.diagnostic->competing_path == "s0.unit");
    }

    SUBCASE("WeAct channel conflict names the exact pin owning that channel")
    {
        // Multi-pin grouped shared timer claims: PA0 (TIM2 CH1), PA1 (TIM2 CH2), colliding on PA5 (TIM2 CH1).
        AllocationDomain domain{hw::kBoardWeactMiniStm32h723, {}, {}, {}};
        domain.instances.push_back({
            "pair0",
            {need(1, Fn::ServoPwm, 1, 10), need(2, Fn::ServoPwm, 1, 10)},
            {{1, fixed(hw::stm32Pin('A', 1), "pair0.ch2")},
             {2, fixed(hw::stm32Pin('A', 0), "pair0.ch1")},
             {10, fixed(2, "pair0.unit")}},
            20, 50,
        });
        domain.instances.push_back(servo("s1", fixed(hw::stm32Pin('A', 5), "s1.pin"),
                                        fixed(2, "s1.unit"), fixed(hw::kNoUnit, "s1.timer"), 50));
        AllocationBudget budget{0};
        const auto res = solveAllocationDomain(domain, budget);
        REQUIRE(res.status == AllocationStatus::Infeasible);
        REQUIRE(res.diagnostic.has_value());
        CHECK(res.diagnostic->resource.conflict == hw::ConflictKind::ChannelConflict);
        CHECK(res.diagnostic->path == "s1.pin");
        CHECK(res.diagnostic->competing_path == "pair0.ch1");
    }

    SUBCASE("coupled infeasibility passing counting bounds does not fabricate a competing peer")
    {
        // Two channels on one timer: 3 pins {PA0, PA1, PA2} exist, each pair fits,
        // but 2 auto servos on TIM2 restricted to {PA0, PA5} (both CH1!) cannot both run.
        AllocationDomain domain{hw::kBoardWeactMiniStm32h723, {}, {}, {
            servo("s0", automatic("s0.pin", {}, hw::stm32Pin('A', 0), hw::stm32Pin('A', 0)),
                  fixed(2, "s0.unit"), fixed(hw::kNoUnit, "s0.timer"), 50),
            servo("s1", automatic("s1.pin", {}, hw::stm32Pin('A', 5), hw::stm32Pin('A', 5)),
                  fixed(2, "s1.unit"), fixed(hw::kNoUnit, "s1.timer"), 50),
        }};
        // Replace fixed s0/s1 units with auto restricted to TIM2 so counting passes (1 timer needed, 1 available).
        domain.instances[0].fields.at(2) = automatic("s0.unit", {}, 2, 2);
        domain.instances[1].fields.at(2) = automatic("s1.unit", {}, 2, 2);
        AllocationBudget budget{10'000};
        const auto res = solveAllocationDomain(domain, budget);
        REQUIRE(res.status == AllocationStatus::Infeasible);
        REQUIRE(res.diagnostic.has_value());
        CHECK(res.diagnostic->severity == AllocationDiagnosticSeverity::Error);
        CHECK(res.diagnostic->competing_path.empty());
        CHECK(domain.instances[0].fields.at(1).value == hw::kNoPin);
        CHECK(domain.instances[1].fields.at(1).value == hw::kNoPin);
    }

    SUBCASE("zero-budget fixed layout validates without charging work")
    {
        AllocationDomain valid{hw::kBoardEsp32s3Devkit, {}, {}, {
            servo("s0", fixed(4, "s0.pin"), fixed(0, "s0.unit"), fixed(0, "s0.timer"), 50),
        }};
        AllocationBudget budget{0};
        const auto ok = solveAllocationDomain(valid, budget);
        CHECK(ok.status == AllocationStatus::Optimal);
        CHECK_FALSE(budget.exhausted);
    }
}

namespace
{
// The refusal of a layout that has no solution.
AllocationDiagnostic refusal(const hw::Board &board, std::vector<AllocationInstance> instances, hw::PinSet reserved = {})
{
    AllocationDomain domain{board, {}, reserved, std::move(instances)};
    AllocationBudget budget{kDefaultAllocationWorkLimit};
    auto result = solveAllocationDomain(domain, budget);
    REQUIRE(result.status == AllocationStatus::Infeasible);
    REQUIRE(result.diagnostic.has_value());
    CHECK_FALSE(budget.exhausted);
    return *result.diagnostic;
}

void checkRefusal(const AllocationDiagnostic &found, hw::ConflictKind kind, std::string_view path,
                  std::string_view message, std::string_view competing = {})
{
    CHECK(found.resource.conflict == kind);
    CHECK(found.path == path);
    CHECK(found.message == message);
    CHECK(found.competing_path == competing);
}
} // namespace

TEST_CASE("allocation names a fixed field that no pin choice can satisfy")
{
    using enum hw::ConflictKind;
    const auto &s3 = hw::kBoardEsp32s3Devkit;
    const auto &weact = hw::kBoardWeactMiniStm32h723;
    const auto s3Servo = [](const std::string &name, AllocationField unit, AllocationField timer, uint32_t hz = 50) {
        return servo(name, automatic(name + ".pin"), std::move(unit), std::move(timer), hz);
    };
    const auto weactServo = [](const std::string &name, AllocationField pin, AllocationField unit, uint32_t hz) {
        return servo(name, std::move(pin), std::move(unit), fixed(hw::kNoUnit, name + ".timer"), hz);
    };
    SUBCASE("a reserved pin")
    {
        hw::PinSet reserved;
        reserved.insert(4);
        checkRefusal(refusal(s3, {servo("s", fixed(4, "s.pin"), automatic("s.unit"), automatic("s.timer"), 50)}, reserved),
                     PinReserved, "s.pin", "pin is reserved");
    }
    SUBCASE("a pin that the chip doesn't have")
    {
        checkRefusal(refusal(s3, {servo("s", fixed(200, "s.pin"), automatic("s.unit"), automatic("s.timer"), 50)}),
                     NoSuchPin, "s.pin", "pin is unavailable on this board");
    }
    SUBCASE("a pin that only reads")
    {
        constexpr std::array pins{hw::PinDesc{1, "input", hw::pin_flag::kInputOnly}, hw::PinDesc{2}};
        constexpr std::array pools{hw::PeripheralPool{hw::PeripheralKind::Ledc, 0, 8, 0, 4}};
        const hw::Mcu mcu{.gpio_matrix = true, .pins = pins, .pools = pools};
        checkRefusal(refusal({.mcu = &mcu}, {servo("s", fixed(1, "s.pin"), automatic("s.unit"), automatic("s.timer"), 50)}),
                     InputOnly, "s.pin", "pin only supports input");
    }
    SUBCASE("a pin that must not drive at reset")
    {
        checkRefusal(refusal(s3, {servo("s", fixed(0, "s.pin"), automatic("s.unit"), automatic("s.timer"), 50)}),
                     UnsafeAtReset, "s.pin", "pin is unsafe for output at reset");
    }
    SUBCASE("a pin without the function")
    {
        checkRefusal(refusal(weact, {weactServo("s", fixed(hw::stm32Pin('C', 0), "s.pin"), automatic("s.unit"), 50)}),
                     PinFunction, "s.pin", "pin cannot serve this function");
    }
    SUBCASE("a unit left out")
    {
        checkRefusal(refusal(s3, {s3Servo("s", fixed(hw::kNoUnit, "s.unit"), automatic("s.timer"))}),
                     UnitRequired, "s.unit", "a peripheral unit or frequency unit is required");
    }
    SUBCASE("a unit beyond the pool")
    {
        checkRefusal(refusal(s3, {s3Servo("s", fixed(8, "s.unit"), automatic("s.timer"))}),
                     InvalidUnit, "s.unit", "peripheral unit is invalid or reserved");
    }
    SUBCASE("a unit with too few chip selects")
    {
        checkRefusal(refusal(s3, {spiBus("spi", 4, fixed(3, "spi.unit"))}),
                     CsLimit, "spi.unit", "SPI unit has too few chip selects");
    }
    SUBCASE("a unit that two instances ask for")
    {
        checkRefusal(refusal(s3, {s3Servo("s0", fixed(0, "s0.unit"), automatic("s0.timer")),
                                  s3Servo("s1", fixed(0, "s1.unit"), automatic("s1.timer"))}),
                     UnitBusy, "s1.unit", "peripheral unit is already claimed", "s0.unit");
    }
    SUBCASE("a shared timer at two frequencies")
    {
        const auto pin = [](const std::string &path) { return automatic(path); };
        checkRefusal(refusal(weact, {weactServo("s0", pin("s0.pin"), fixed(2, "s0.unit"), 50),
                                     weactServo("s1", pin("s1.pin"), fixed(2, "s1.unit"), 100)}),
                     FrequencyConflict, "s1.unit", "timer is already used at a different frequency", "s0.unit");
    }
    SUBCASE("a frequency unit left out")
    {
        checkRefusal(refusal(s3, {s3Servo("s", automatic("s.unit"), fixed(hw::kNoUnit, "s.timer"))}),
                     UnitRequired, "s.timer", "a peripheral unit or frequency unit is required");
    }
    SUBCASE("a frequency unit beyond the pool")
    {
        checkRefusal(refusal(s3, {s3Servo("s", automatic("s.unit"), fixed(4, "s.timer"))}),
                     InvalidUnit, "s.timer", "peripheral unit is invalid or reserved");
    }
    SUBCASE("a frequency unit at two frequencies")
    {
        checkRefusal(refusal(s3, {s3Servo("s0", automatic("s0.unit"), fixed(0, "s0.timer")),
                                  s3Servo("s1", automatic("s1.unit"), fixed(0, "s1.timer"), 100)}),
                     FrequencyConflict, "s1.timer", "timer is already used at a different frequency", "s0.timer");
    }
}

TEST_CASE("allocation counts shared timers and pins before it searches")
{
    const auto &weact = hw::kBoardWeactMiniStm32h723;
    const auto onTim2 = [](const std::string &name, uint32_t hz) {
        return servo(name, automatic(name + ".pin"), automatic(name + ".unit", {}, 2, 2),
                     fixed(hw::kNoUnit, name + ".timer"), hz);
    };
    SUBCASE("more frequencies than timers")
    {
        checkRefusal(refusal(weact, {onTim2("s0", 50), onTim2("s1", 100)}), hw::ConflictKind::FrequencyConflict,
                     "s1.unit", "Timer: 2 distinct frequencies needed, 1 timers available");
    }
    SUBCASE("an encoder and a servo on one timer")
    {
        checkRefusal(refusal(weact, {encoder("e", automatic("e.a"), automatic("e.b"), automatic("e.unit", {}, 2, 2)),
                                     onTim2("s", 50)}),
                     hw::ConflictKind::PoolExhausted, "e.unit", "Timer: 2 units needed, 1 available");
    }
    SUBCASE("a servo without a frequency still needs a timer")
    {
        AllocationDomain domain{weact, {}, {}, {onTim2("s", 0)}};
        AllocationBudget budget{kDefaultAllocationWorkLimit};
        CHECK(solveAllocationDomain(domain, budget).status == AllocationStatus::Optimal);
        CHECK(domain.instances[0].fields.at(2).value == 2);
    }
    SUBCASE("two servos on one pin")
    {
        const auto onPin4 = [](const std::string &name) {
            return servo(name, automatic(name + ".pin", {}, 4, 4), automatic(name + ".unit"), automatic(name + ".timer"), 50);
        };
        checkRefusal(refusal(hw::kBoardEsp32s3Devkit, {onPin4("s0"), onPin4("s1")}), hw::ConflictKind::PoolExhausted,
                     "s1.pin", "GPIO: 2 pins needed, 1 available");
    }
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
    verifyLayoutWithChecker(domain);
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
    verifyLayoutWithChecker(domain);
}

TEST_CASE("allocation places instances that need the same fixed-function timers together")
{
    AllocationDomain domain{hw::kBoardWeactMiniStm32h723, {}, {}, {}};
    const auto add = [&](std::string label, std::vector<PlanningPinNeed> pins, uint32_t hz) {
        AllocationInstance instance{std::move(label), std::move(pins), {}, hz ? uint16_t{20} : hw::kNoParamId, hz};
        for (const auto &pin : instance.pins)
        {
            for (const auto id : {pin.param_id, pin.unit_param_id})
            {
                if (id != hw::kNoParamId)
                {
                    instance.fields.try_emplace(id, automatic(instance.label + "." + std::to_string(id)));
                }
            }
        }
        domain.instances.push_back(std::move(instance));
    };
    size_t encoders = 3;
    size_t servos = 2;
    bool wired = false;
    bool buses = true;
    // The joint search alone keeps three timers here within its work limit.
    SUBCASE("a full mix of peripherals") {}
    SUBCASE("a full mix around a wired pin") { wired = true; }
    SUBCASE("four encoders, which no one-by-one order placed")
    {
        wired = true;
        buses = false;
        encoders = 4;
        servos = 0;
    }
    if (buses)
    {
        add("i2c", {need(1, Fn::I2cSda, 1, 10), need(2, Fn::I2cScl, 1, 10)}, 0);
        add("spi", {need(1, Fn::SpiSclk, 1, 10), need(2, Fn::SpiMosi, 1, 10), need(3, Fn::SpiMiso, 1, 10),
                    need(4, Fn::SpiCs, 1, 10)}, 0);
    }
    for (size_t i = 0; i < 4; ++i)
    {
        add("motor" + std::to_string(i), {need(1, Fn::MotorPwm, 0, 10), need(2, Fn::GpioOut)}, 20'000);
    }
    for (size_t i = 0; i < servos; ++i) { add("servo" + std::to_string(i), {need(1, Fn::ServoPwm, 0, 10)}, 50); }
    for (size_t i = 0; i < encoders; ++i)
    {
        add("encoder" + std::to_string(i), {need(1, Fn::EncoderA, 1, 10), need(2, Fn::EncoderB, 1, 10)}, 0);
    }
    // A pin that is already wired stays, and nothing else takes it.
    if (wired) { domain.instances.back().fields.at(1) = fixed(hw::stm32Pin('A', 6), "wired"); }

    auto repeat = domain;
    AllocationBudget budget{kDefaultAllocationWorkLimit};
    const auto status = solveAllocationDomain(domain, budget).status;
    REQUIRE((status == AllocationStatus::Optimal || status == AllocationStatus::Feasible));
    verifyLayoutWithChecker(domain);
    if (wired) { CHECK(domain.instances.back().fields.at(1).value == hw::stm32Pin('A', 6)); }
    std::set<uint8_t> timers;
    for (const auto &instance : domain.instances)
    {
        if (instance.frequency_hz) { timers.insert(instance.fields.at(10).value); }
    }
    CHECK(timers.size() <= 2);

    AllocationBudget same{kDefaultAllocationWorkLimit};
    CHECK(solveAllocationDomain(repeat, same).status == status);
    CHECK(same.remaining == budget.remaining);
    for (size_t i = 0; i < domain.instances.size(); ++i)
    {
        for (const auto &[id, field] : domain.instances[i].fields)
        {
            CHECK(repeat.instances[i].fields.at(id).value == field.value);
        }
    }
}

TEST_CASE("allocation solves representative mixed layouts within the default budget")
{
    const auto *board = &hw::kBoardEsp32s3Devkit;
    bool large = false;
    SUBCASE("S3 main with both buses") { large = true; }
    SUBCASE("WeAct alternate function groups") { board = &hw::kBoardWeactMiniStm32h723; }
    SUBCASE("WeAct dense with both buses") { board = &hw::kBoardWeactMiniStm32h723; large = true; }
    SUBCASE("SPI aux overlay") { board = &hw::kBoardEsp32s3AuxDevkitSpi; }
    SUBCASE("I2C aux overlay") { board = &hw::kBoardEsp32s3AuxDevkitI2c; }
    auto domain = mixedLayout(*board, large);
    AllocationBudget budget{kDefaultAllocationWorkLimit};
    const auto res = solveAllocationDomain(domain, budget);
    CHECK(res.status == AllocationStatus::Optimal);
    verifyLayoutWithChecker(domain);

    // Check optimal clock sharing for 50 Hz + 100 Hz servos + 20 kHz motors.
    if (board->mcu->gpio_matrix)
    {
        std::set<uint8_t> timers;
        for (int i = 0; i < (large ? 4 : 2); ++i)
        {
            timers.insert(domain.instances[static_cast<size_t>(i)].fields.at(3).value);
        }
        CHECK(timers.size() == (large ? 2 : 1));
    }
    else
    {
        for (const auto &inst : domain.instances)
        {
            for (const auto &pin_need : inst.pins)
            {
                CHECK(inst.fields.at(pin_need.param_id).value != hw::stm32Pin('A', 15));
                if (pin_need.unit_param_id != hw::kNoParamId)
                {
                    CHECK(inst.fields.at(pin_need.unit_param_id).value != 5);
                }
            }
        }
    }
}
