// The `<pin>.drive` settings on a main controller: what the core refuses (pin_drive/D-16),
// and the level each module gives its pins at open, live and after a reopen
// (plans/pin_drive/design.md §5). `fake_pin_drive` records the levels.

#include "doctest.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <vector>

#include "aux_module_manual.hpp"
#include "core/core.hpp"
#include "core/persistence.hpp"
#include "core_os/clock.hpp"
#include "diag_table.hpp"
#include "drivelink/hwcaps/registry.hpp"
#include "drivelink/protocol/gen/type_actuator_pwm_dir.hpp"
#include "drivelink/protocol/gen/type_actuator_servo_pwm.hpp"
#include "drivelink/protocol/gen/type_bus_i2c.hpp"
#include "drivelink/protocol/gen/type_bus_spi.hpp"
#include "drivelink/protocol/gen/type_link_aux.hpp"
#include "drivelink/protocol/gen/type_loop.hpp"
#include "fake_bus_master.hpp"
#include "fake_motor_hw.hpp"
#include "fake_pin_drive.hpp"
#include "fake_servo_hw.hpp"
#include "mod_aux_link/module.hpp"
#include "mod_bus/bus.hpp"
#include "mod_bus/modules.hpp"
#include "mod_motor/modules.hpp"
#include "mod_servo/modules.hpp"

namespace {

namespace hw = drivelink::hwcaps;
namespace defs = drivelink::protocol::defs;
namespace codes = defs::diag::codes;
namespace pwm = defs::actuator_pwm_dir;
namespace servo = defs::actuator_servo_pwm;
namespace spi = defs::bus_spi;
namespace i2c = defs::bus_i2c;
namespace la = defs::link_aux;
using core::Detail;
using core::Result;
using fake_pin_drive::level;
using hw::DriveLevel;

constexpr uint32_t kLow = static_cast<uint32_t>(DriveLevel::Low);
constexpr uint32_t kMedium = static_cast<uint32_t>(DriveLevel::Medium);
constexpr uint32_t kHigh = static_cast<uint32_t>(DriveLevel::High);
constexpr uint32_t kVeryHigh = static_cast<uint32_t>(DriveLevel::VeryHigh);

constexpr core_os::Err kDriveError = -5;

/// The S3's pins with a table that lacks `medium` and stops pin 6 at `high`.
constexpr std::array<hw::DriveLevelDesc, 3> kGapLevels{{
    {DriveLevel::Low, 0U, 10U, 50U, 0U, false},
    {DriveLevel::High, 7U, 40U, 50U, 0U, false},
    {DriveLevel::VeryHigh, 9U, 80U, 50U, 0U, true},
}};
constexpr std::array<hw::DrivePin, 1> kGapPins{{{6U, DriveLevel::Low, DriveLevel::High}}};

struct GapBoard {
    explicit GapBoard(hw::DriveTable drive) : mcu(hw::kMcuEsp32s3), board(hw::kBoardEsp32s3Devkit)
    {
        mcu.drive = drive;
        board.mcu = &mcu;
    }
    hw::Mcu mcu;
    hw::Board board;
};

const hw::DriveTable kGapTable{kGapLevels, DriveLevel::Low, DriveLevel::Low, kGapPins};

constexpr uint8_t kI2cLoop = 1;

struct Entry {
    uint8_t type;
    std::vector<core::ParamPair> pairs;
    uint8_t loop = 0;
};

/// A core on `board` with one instance of each entry. Loop 0 is real-time, loop 1 (`kI2cLoop`)
/// is not, which `bus.i2c` needs.
struct Rig {
    Manual manual;
    core_os::KvStore store;
    core::CoreConfig config;
    core::Core c;
    std::array<const core::ModuleType *, 5> types{mod_motor::kHardwareTypes[0], &mod_servo::kServoPwmType,
                                                  &mod_bus::kSpiType, &mod_bus::kI2cType,
                                                  &mod_aux_link::kAuxLinkType};

    Rig(const hw::Board &board, const std::vector<Entry> &entries, core_os::Err drive_error = core_os::kOk,
        std::optional<uint32_t> actual_hz = {})
        : config(configFor(board)), c(config)
    {
        fake_pin_drive::reset();
        fake_pin_drive::error = drive_error;
        fake_motor_hw::reset();
        fake_servo_hw::reset();
        fake_bus_master::boot0 = {};
        fake_bus_master::spi = {};
        fake_bus_master::spi.actual_hz = actual_hz;
        fake_bus_master::i2c = {};
        std::vector<core::persist::StoredInstance> layout(entries.size() + 2U);
        for (uint8_t i = 0; i < 2U; ++i) {
            layout[i].type_id = defs::kLoopTypeId;
            layout[i].instance = i;
            layout[i].loop = core::kNoLoop;
            std::snprintf(layout[i].label, sizeof(layout[i].label), "loop%u", static_cast<unsigned>(i));
            layout[i].pairs = {{defs::loop::kRateHz, 100}, {defs::loop::kRealtime, i == 0U ? 1U : 0U}};
        }
        for (size_t i = 0; i < entries.size(); ++i) {
            auto &item = layout[i + 2U];
            item.type_id = entries[i].type;
            item.loop = entries[i].loop;
            std::snprintf(item.label, sizeof(item.label), "m%u", static_cast<unsigned>(i));
            item.pairs = entries[i].pairs;
        }
        REQUIRE(core::persist::saveConfig(store, 1, layout, {}).ok());
        REQUIRE(c.init(types).ok());
        REQUIRE(c.boot(core::prepareBoot(store, board)).ok());
    }

    static core::CoreConfig configFor(const hw::Board &board)
    {
        core::CoreConfig config;
        config.board = &board;
        return config;
    }

    core::InstanceState state(uint8_t type) const
    {
        const auto *record = c.findRecord(type, 0);
        REQUIRE(record != nullptr);
        return record->state;
    }

    bool running(uint8_t type) const { return state(type) == core::InstanceState::Running; }

    core::Status set(uint8_t type, uint16_t id, uint32_t bits)
    {
        const core::SetEntry entry{{type, 0, id}, bits};
        uint32_t applied = 0;
        core::PendingSet pending;
        const core::Status st = c.params().stage({&entry, 1}, {&applied, 1}, pending);
        if (!st.ok() || !pending.active()) {
            return st;
        }
        pending.loop->runTick(1);
        return c.params().complete(pending, 0);
    }

    uint32_t get(uint8_t type, uint16_t id) const
    {
        const auto *record = c.findRecord(type, 0);
        REQUIRE(record != nullptr);
        const size_t i = record->itemIndex(id);
        return core::loadValue(record->desc->items[i].type, record->bindings[i].ptr);
    }

    ~Rig() { fake_pin_drive::reset(); }
};

/// The one InitFailed report of `code`: its stage and driver error.
void checkInitFailed(const defs::diag::Code &code, uint32_t stage)
{
    std::vector<core_os::native::RecordedReport> found;
    for (const auto &r : core_os::native::recordedReports()) {
        if (r.code.source == code.source && r.code.code == code.code) {
            found.push_back(r);
        }
    }
    REQUIRE(found.size() == 1U);
    CHECK(found[0].arg0 == stage);
    CHECK(found[0].err == kDriveError);
}

bool active(const defs::diag::Code &code)
{
    auto &table = core_os::native::diagTable();
    const auto slot = table.resolve(code.slot, 0);
    if (slot >= diag::detail::kRuntimeSlots) {
        return code.disarms ? core_os::diagDisarmsActive() : core_os::diagBlocksArm();
    }
    return (table.read(slot).state & diag::protocol::kStateActive) != 0;
}

Entry motor(uint32_t pwm_pin, uint32_t dir_pin, std::vector<core::ParamPair> extra = {})
{
    Entry e{pwm::kTypeId, {{pwm::kPwmPin, pwm_pin}, {pwm::kDirPin, dir_pin}, {pwm::kUnit, 0}}};
    e.pairs.insert(e.pairs.end(), extra.begin(), extra.end());
    return e;
}

Entry i2cBus(std::vector<core::ParamPair> extra = {})
{
    Entry e{i2c::kTypeId, {{i2c::kUnit, 0}, {i2c::kSda, 4}, {i2c::kScl, 5}, {i2c::kBoot0, 16}}, kI2cLoop};
    e.pairs.insert(e.pairs.end(), extra.begin(), extra.end());
    return e;
}

/// The WeAct H723's SPI2, on the pins its aux link uses.
constexpr uint8_t kSclk = hw::stm32Pin('B', 13);
constexpr uint8_t kMiso = hw::stm32Pin('B', 14);
constexpr uint8_t kMosi = hw::stm32Pin('B', 15);
constexpr uint8_t kCs = hw::stm32Pin('B', 12);

Entry spiBus(std::vector<core::ParamPair> extra = {})
{
    Entry e{spi::kTypeId,
            {{spi::kUnit, 2}, {spi::kSclk, kSclk}, {spi::kMosi, kMosi}, {spi::kMiso, kMiso}, {spi::kCs0, kCs}}};
    e.pairs.insert(e.pairs.end(), extra.begin(), extra.end());
    return e;
}

constexpr std::array kSpiPins{kSclk, kMosi, kCs};

void checkSpiPins(DriveLevel expected)
{
    for (const uint8_t pin : kSpiPins) {
        CAPTURE(pin);
        CHECK(level(pin) == expected);
    }
    CHECK(level(kMiso) == DriveLevel::Auto); // an input: never set
}

} // namespace

TEST_CASE("Pin drive: a live SET refuses a level the chip or the pin lacks")
{
    const GapBoard gap(kGapTable);
    Rig rig(gap.board, {motor(4, 6)});
    REQUIRE(rig.running(pwm::kTypeId));
    CHECK(level(4) == DriveLevel::Low);

    const core::Status st = rig.set(pwm::kTypeId, pwm::kPwmPinDrive, kMedium);
    CHECK(st.result == Result::InvalidArgument);
    CHECK(st.detail == Detail::DriveUnavailable);
    CHECK(level(4) == DriveLevel::Low);
    CHECK(rig.get(pwm::kTypeId, pwm::kPwmPinDrive) == 0);

    CHECK(rig.set(pwm::kTypeId, pwm::kPwmPinDrive, kVeryHigh).ok());
    CHECK(level(4) == DriveLevel::VeryHigh);
    CHECK(rig.set(pwm::kTypeId, pwm::kDirPinDrive, kVeryHigh).detail == Detail::DriveUnavailable); // pin 6's limit
    CHECK(rig.set(pwm::kTypeId, pwm::kDirPinDrive, kHigh).ok());
    CHECK(level(6) == DriveLevel::High);
    CHECK(rig.set(pwm::kTypeId, pwm::kPwmPinDrive, 0).ok());
    CHECK(level(4) == DriveLevel::Low);
}

TEST_CASE("Pin drive: a saved level the pin lacks fails the instance at boot, and an offline SET is checked")
{
    const GapBoard gap(kGapTable);
    Rig rig(gap.board, {motor(4, 6, {{pwm::kDirPinDrive, kVeryHigh}})});
    CHECK(rig.state(pwm::kTypeId) == core::InstanceState::Invalid);
    CHECK(rig.c.layoutInvalid());
    const auto reports = core_os::native::recordedReports();
    const auto it = std::ranges::find_if(reports, [](const auto &r) {
        return r.code.source == codes::core::kLayoutInvalid.source && r.code.code == codes::core::kLayoutInvalid.code;
    });
    REQUIRE(it != reports.end());
    CHECK(it->arg1 == static_cast<uint32_t>(Detail::DriveUnavailable));
    CHECK(fake_pin_drive::sets == 0);

    CHECK(rig.set(pwm::kTypeId, pwm::kDirPinDrive, kMedium).detail == Detail::DriveUnavailable);
    CHECK(rig.set(pwm::kTypeId, pwm::kDirPinDrive, kHigh).accepted());
}

TEST_CASE("Pin drive: a pin and its drive are checked together while the pin is pending")
{
    const GapBoard gap(kGapTable);
    Rig rig(gap.board, {motor(4, 5, {{pwm::kPwmPinDrive, kVeryHigh}})});
    REQUIRE(rig.running(pwm::kTypeId));

    // Pin 6 can't take the running very_high.
    CHECK(rig.set(pwm::kTypeId, pwm::kPwmPin, 6).detail == Detail::DriveUnavailable);
    REQUIRE(rig.set(pwm::kTypeId, pwm::kPwmPinDrive, kHigh).ok());
    REQUIRE(rig.set(pwm::kTypeId, pwm::kPwmPin, 6).accepted());
    // The running pin 4 could take it, the pending pin 6 not.
    CHECK(rig.set(pwm::kTypeId, pwm::kPwmPinDrive, kVeryHigh).detail == Detail::DriveUnavailable);
    CHECK(level(4) == DriveLevel::High);
    CHECK(rig.set(pwm::kTypeId, pwm::kPwmPinDrive, kLow).ok());

    // The pending copy takes a live change into account: from low, pin 7 and back.
    REQUIRE(rig.set(pwm::kTypeId, pwm::kPwmPin, 7).accepted());
    REQUIRE(rig.set(pwm::kTypeId, pwm::kPwmPinDrive, kVeryHigh).ok());
    CHECK(rig.set(pwm::kTypeId, pwm::kPwmPin, 6).detail == Detail::DriveUnavailable);
    REQUIRE(rig.c.save().ok());
}

TEST_CASE("Pin drive: an instance that is only pending is checked too")
{
    const GapBoard gap(kGapTable);
    Rig rig(gap.board, {});
    uint8_t inst = 0;
    REQUIRE(rig.c.addInstance(pwm::kTypeId, 0, "new", inst).ok());
    const auto set = [&](uint16_t id, uint32_t bits) {
        const core::SetEntry entry{{pwm::kTypeId, inst, id}, bits};
        uint32_t applied = 0;
        return rig.c.params().set({&entry, 1}, {&applied, 1});
    };
    REQUIRE(set(pwm::kUnit, 0).accepted());
    REQUIRE(set(pwm::kPwmPin, 6).accepted());
    CHECK(set(pwm::kPwmPinDrive, kMedium).detail == Detail::DriveUnavailable);
    CHECK(set(pwm::kPwmPinDrive, kVeryHigh).detail == Detail::DriveUnavailable);
    CHECK(set(pwm::kPwmPinDrive, kHigh).accepted());
}

TEST_CASE("Pin drive: an MCU without a table takes auto only and writes nothing")
{
    const GapBoard bare(hw::DriveTable{});
    Rig rig(bare.board, {motor(4, 5)});
    REQUIRE(rig.running(pwm::kTypeId));
    CHECK(fake_pin_drive::sets == 0);
    CHECK(rig.set(pwm::kTypeId, pwm::kPwmPinDrive, kLow).detail == Detail::DriveUnavailable);
    CHECK(rig.set(pwm::kTypeId, pwm::kPwmPinDrive, 0).ok());
    CHECK(fake_pin_drive::sets == 0);
}

TEST_CASE("Pin drive: a layout saved without the settings gives every pin its level of before")
{
    SUBCASE("ESP32-S3: the pin's reset level")
    {
        Rig rig(hw::kBoardEsp32s3Devkit,
                {motor(6, 17), {servo::kTypeId, {{servo::kPwmPin, 8}, {servo::kUnit, 0}, {servo::kLedcTimer, 0}}},
                 i2cBus(), {la::kTypeId, {{la::kBus, defs::wiringRef(i2c::kTypeId, 0)}, {la::kNodeId, 0x28}, {la::kNrst, 21}}, kI2cLoop}});
        for (const uint8_t type : {pwm::kTypeId, servo::kTypeId, i2c::kTypeId, la::kTypeId}) {
            CAPTURE(type);
            REQUIRE(rig.running(type));
        }
        for (const uint8_t pin : {6, 8, 4, 5, 16, 21}) {
            CAPTURE(pin);
            CHECK(level(pin) == DriveLevel::High);
        }
        CHECK(level(17) == DriveLevel::Medium);
    }
    SUBCASE("H723: medium, and low on the reset line")
    {
        constexpr uint8_t kBoot0 = hw::stm32Pin('D', 8);
        constexpr uint8_t kNrst = hw::stm32Pin('D', 9);
        Rig rig(hw::kBoardWeactMiniStm32h723,
                {spiBus({{spi::kBoot0, kBoot0}}),
                 {la::kTypeId, {{la::kBus, defs::wiringRef(spi::kTypeId, 0)}, {la::kNodeId, 0}, {la::kNrst, kNrst}}}});
        REQUIRE(rig.running(spi::kTypeId));
        REQUIRE(rig.running(la::kTypeId));
        checkSpiPins(DriveLevel::Medium);
        CHECK(level(kBoot0) == DriveLevel::Medium);
        CHECK(level(kNrst) == DriveLevel::Low);
        CHECK(rig.get(spi::kTypeId, spi::kActualClockHz) == 10'000'000);
    }
}

TEST_CASE("Pin drive: auto on bus.spi follows the clock the driver took, up a level and back")
{
    // The driver rounds down: 60 MHz is asked for in every case.
    struct Case {
        uint32_t actual_hz;
        DriveLevel expected;
    };
    for (const Case &step : {Case{30'000'000, DriveLevel::Medium}, Case{32'000'000, DriveLevel::High},
                             Case{48'000'000, DriveLevel::VeryHigh}, Case{32'000'000, DriveLevel::High},
                             Case{24'000'000, DriveLevel::Medium},
                             Case{0, DriveLevel::Medium}}) { // 0: not known
        CAPTURE(step.actual_hz);
        Rig rig(hw::kBoardWeactMiniStm32h723, {spiBus({{spi::kClockHz, 60'000'000}})}, core_os::kOk, step.actual_hz);
        REQUIRE(rig.running(spi::kTypeId));
        checkSpiPins(step.expected);
        CHECK(rig.get(spi::kTypeId, spi::kActualClockHz) == step.actual_hz);
        auto *bus = static_cast<mod_bus::Bus *>(
            rig.c.findRecord(spi::kTypeId, 0)->object->queryInterface(mod_bus::kBusInterface));
        CHECK(bus->actualClockHz() == step.actual_hz);
        CHECK(bus->clockHz() == 60'000'000);
        CHECK(bus->exchangeTimeUs(64, 64) > 0);

        // Live: one pin leaves auto and returns to the level of the same clock.
        REQUIRE(rig.set(spi::kTypeId, spi::kMosiDrive, kLow).ok());
        CHECK(level(kMosi) == DriveLevel::Low);
        CHECK(level(kSclk) == step.expected);
        REQUIRE(rig.set(spi::kTypeId, spi::kMosiDrive, 0).ok());
        checkSpiPins(step.expected);
    }
}

TEST_CASE("Pin drive: every setting is applied at open and live, and locked while armed")
{
    struct Case {
        std::vector<Entry> entries;
        uint8_t type;
        uint16_t id;
        uint8_t pin;
    };
    const Entry i2c_bus = i2cBus({{i2c::kSdaDrive, kMedium}, {i2c::kSclDrive, kMedium}, {i2c::kBoot0Drive, kMedium}});
    const Case cases[]{
        {{motor(6, 7, {{pwm::kPwmPinDrive, kMedium}})}, pwm::kTypeId, pwm::kPwmPinDrive, 6},
        {{motor(6, 7, {{pwm::kDirPinDrive, kMedium}})}, pwm::kTypeId, pwm::kDirPinDrive, 7},
        {{{servo::kTypeId, {{servo::kPwmPin, 8}, {servo::kUnit, 0}, {servo::kLedcTimer, 0}, {servo::kPwmPinDrive, kMedium}}}},
         servo::kTypeId, servo::kPwmPinDrive, 8},
        {{i2c_bus}, i2c::kTypeId, i2c::kSdaDrive, 4},
        {{i2c_bus}, i2c::kTypeId, i2c::kSclDrive, 5},
        {{i2c_bus}, i2c::kTypeId, i2c::kBoot0Drive, 16},
        {{i2cBus(), {la::kTypeId, {{la::kBus, defs::wiringRef(i2c::kTypeId, 0)}, {la::kNodeId, 0x28}, {la::kNrst, 21}, {la::kNrstDrive, kMedium}}, kI2cLoop}},
         la::kTypeId, la::kNrstDrive, 21},
    };
    for (const Case &test : cases) {
        CAPTURE(test.type);
        CAPTURE(test.id);
        Rig rig(hw::kBoardEsp32s3Devkit, test.entries);
        REQUIRE(rig.running(test.type));
        CHECK(level(test.pin) == DriveLevel::Medium);
        REQUIRE(rig.set(test.type, test.id, kVeryHigh).ok());
        CHECK(level(test.pin) == DriveLevel::VeryHigh);

        rig.c.params().setArmed(true);
        const unsigned sets = fake_pin_drive::sets;
        const core::Status st = rig.set(test.type, test.id, kLow);
        CHECK(st.result == Result::Armed);
        CHECK(st.detail == Detail::LockedWhileArmed);
        CHECK(fake_pin_drive::sets == sets);
        rig.c.params().setArmed(false);
    }
}

TEST_CASE("Pin drive: a reopened I2C bus gets its levels back")
{
    Rig rig(hw::kBoardEsp32s3Devkit, {i2cBus({{i2c::kSdaDrive, kLow}})});
    auto &instance = *rig.c.findRecord(i2c::kTypeId, 0)->object;
    auto &bus = *static_cast<mod_bus::Bus *>(instance.queryInterface(mod_bus::kBusInterface));
    REQUIRE(bus.attach(0x28));
    // A live change counts, not the level at start.
    REQUIRE(rig.set(i2c::kTypeId, i2c::kSclDrive, kVeryHigh).ok());
    fake_pin_drive::reset(); // as the STM32 driver's own open does
    fake_bus_master::i2c.calls.clear();
    fake_bus_master::i2c.transfer_error = fake_bus_master::kDriverError;
    constexpr std::array<uint8_t, 4> kRequest{1, 2, 3, 4};
    REQUIRE(bus.start(0x28, kRequest, 2));
    const core::TickContext tick{
        .now_us = core_os::nowUs() + 1'000'000, .dt_s = .01F, .elapsed = 1, .period_us = 10'000};
    instance.tick(tick);
    REQUIRE(std::ranges::count(fake_bus_master::i2c.calls,
                               fake_bus_master::I2cCall{fake_bus_master::I2cOperation::Open}) == 1);
    CHECK(level(4) == DriveLevel::Low);
    CHECK(level(5) == DriveLevel::VeryHigh);
    CHECK(level(16) == DriveLevel::High);
}

TEST_CASE("Pin drive: a level the driver refuses fails the start, and shows live")
{
    const Entry servo_entry{servo::kTypeId, {{servo::kPwmPin, 8}, {servo::kUnit, 0}, {servo::kLedcTimer, 0}}};
    SUBCASE("start")
    {
        {
            Rig rig(hw::kBoardEsp32s3Devkit, {motor(6, 7), servo_entry, i2cBus()}, kDriveError);
            CHECK_FALSE(rig.running(pwm::kTypeId));
            CHECK_FALSE(rig.running(servo::kTypeId));
            CHECK_FALSE(rig.running(i2c::kTypeId));
            checkInitFailed(codes::actuator_pwm_dir::kInitFailed, 2);
            checkInitFailed(codes::actuator_servo_pwm::kInitFailed, 2);
            checkInitFailed(codes::bus_i2c::kInitFailed, 6);
            CHECK_FALSE(fake_motor_hw::outputs[0].open);
        }
        Rig rig(hw::kBoardWeactMiniStm32h723, {spiBus()}, kDriveError);
        CHECK_FALSE(rig.running(spi::kTypeId));
        checkInitFailed(codes::bus_spi::kInitFailed, 5);
    }
    SUBCASE("live")
    {
        Rig rig(hw::kBoardEsp32s3Devkit, {motor(6, 7), servo_entry, i2cBus()});
        fake_pin_drive::error = kDriveError;
        CHECK(rig.set(pwm::kTypeId, pwm::kPwmPinDrive, kLow).ok());
        CHECK(active(codes::actuator_pwm_dir::kDriverFault));
        CHECK(rig.set(servo::kTypeId, servo::kPwmPinDrive, kLow).ok());
        CHECK(active(codes::actuator_servo_pwm::kDriverFault));
        CHECK(rig.set(i2c::kTypeId, i2c::kSdaDrive, kLow).ok());
        CHECK(core_os::native::counterTotal(codes::bus_i2c::kDriverErrors, 0) == 1);

        // The faults last until a change succeeds.
        rig.c.loop(0).runTick(1);
        CHECK(active(codes::actuator_pwm_dir::kDriverFault));
        CHECK(active(codes::actuator_servo_pwm::kDriverFault));
        fake_pin_drive::error = core_os::kOk;
        CHECK(rig.set(pwm::kTypeId, pwm::kPwmPinDrive, kMedium).ok());
        CHECK(rig.set(servo::kTypeId, servo::kPwmPinDrive, kMedium).ok());
        CHECK_FALSE(active(codes::actuator_pwm_dir::kDriverFault));
        CHECK_FALSE(active(codes::actuator_servo_pwm::kDriverFault));
    }
}
