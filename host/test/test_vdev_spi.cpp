// vdev's SPI buses with a simulated aux on each chip select: the rules of bus.spi's master (see
// test_vdev_models.cpp), and a link.aux over the real bus.spi module that drives an aux motor.
#include "doctest.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <span>
#include <thread>
#include <vector>

#include "bus_master/spi.hpp"
#include "drivelink/protocol/gen/type_actuator_aux_pwm_dir.hpp"
#include "drivelink/protocol/gen/type_bus_spi.hpp"
#include "drivelink/protocol/gen/type_controller_cascade_pid.hpp"
#include "drivelink/protocol/gen/type_feedback_aux_quadrature.hpp"
#include "drivelink/protocol/gen/type_link_aux.hpp"
#include "mod_aux_link/engine.hpp"
#include "mod_motor/hardware.hpp"
#include "mod_servo/hardware.hpp"
#include "module_test_support.hpp"
#include "real_clock.hpp"
#include "spi_master_sim.hpp"
#include "vdev_model_support.hpp"

namespace {

using namespace vdev_model_test;
using bus_master::SpiMaster;
namespace defs = drivelink::protocol::defs;

// H723 pins with their SPI function (RM0468's alternate functions; docs/bench.example.toml).
constexpr uint8_t kPA5 = hw::stm32Pin('A', 5);   // SPI1 SCK
constexpr uint8_t kPA6 = hw::stm32Pin('A', 6);   // SPI1 MISO
constexpr uint8_t kPA7 = hw::stm32Pin('A', 7);   // SPI1 MOSI
constexpr uint8_t kPB12 = hw::stm32Pin('B', 12); // chip selects can be any pin
constexpr uint8_t kPB13 = hw::stm32Pin('B', 13); // SPI2 SCK
constexpr uint8_t kPB14 = hw::stm32Pin('B', 14); // SPI2 MISO
constexpr uint8_t kPB15 = hw::stm32Pin('B', 15); // SPI2 MOSI
constexpr uint8_t kPC10 = hw::stm32Pin('C', 10); // SPI3 SCK
constexpr uint8_t kPC11 = hw::stm32Pin('C', 11); // SPI3 MISO
constexpr uint8_t kPC12 = hw::stm32Pin('C', 12); // SPI3 MOSI
constexpr uint8_t kPD0 = hw::stm32Pin('D', 0);

core_os::Err openS3(SpiMaster &spi, uint8_t unit = 2, size_t slots = 1, uint32_t hz = 10'000'000)
{
    return spi.open(unit, 12, 11, 13, slots, hz);
}
core_os::Err openH723(SpiMaster &spi, uint32_t hz = 10'000'000) { return spi.open(2, kPB13, kPB15, kPB14, 1, hz); }

/// Waits until the transfer of `slot` has ended, and gives its result.
bus_master::SpiCompletion finish(SpiMaster &spi, size_t slot)
{
    bus_master::SpiCompletion done;
    CHECK(real_clock::waitUntil([&] {
        if (done.pending) { done = spi.poll(slot); }
        return !done.pending;
    }));
    return done;
}

/// What both boards' transfers have in common, on a master with two chip selects at 1 MHz or less.
void checkTransfers(SpiMaster &spi)
{
    CHECK(spi.poll(0).pending); // nothing queued
    std::array<uint8_t, 100> frame{};
    core_os::Err error = 77;
    const int64_t before = core_os::nowUs();
    REQUIRE(spi.queue(0, frame, error));
    CHECK(error == core_os::kOk);
    CHECK(spi.poll(0).pending);
    CHECK_FALSE(spi.queue(0, frame, error)); // one for each chip select
    CHECK(error == core_os::kOk);
    REQUIRE(spi.queue(1, frame, error)); // waits for the first
    const auto transfer_us = static_cast<int64_t>(800'000'000ULL / spi.actualHz());

    const auto first = finish(spi, 0);
    CHECK(core_os::nowUs() >= before + transfer_us);
    CHECK(first.error == core_os::kOk);
    CHECK(first.rx.size() == frame.size());
    REQUIRE(first.start_us.has_value());
    CHECK(*first.start_us >= before);
    const auto second = finish(spi, 1);
    REQUIRE(second.start_us.has_value());
    CHECK(*second.start_us >= *first.start_us + transfer_us);
    CHECK(spi.poll(0).pending); // read once
    CHECK(spi.queue(0, frame, error));
}

/// Whether a transfer is taken on slot 0, whose last one has ended by now but was not read.
bool queueAfterEnd(SpiMaster &spi)
{
    const int64_t end = core_os::nowUs() + 2000;
    CHECK(real_clock::waitUntil([end] { return core_os::nowUs() > end; }));
    core_os::Err error = 77;
    const bool queued = spi.queue(0, std::array<uint8_t, 4>{}, error);
    CHECK(error == core_os::kOk);
    return queued;
}

} // namespace

RULE_CASE("S3-SPI-UNIT")
{
    start(kS3);
    SpiMaster first;
    SpiMaster second;
    CHECK(openS3(first, 2, 4) == core_os::kOk);
    CHECK(openS3(second, 2) == kEspInvalidState);
    CHECK(openS3(second, 3, 4) == kEspInvalidArg);
    CHECK(openS3(second, 3, 3) == core_os::kOk);
    CHECK(first.close() == 0);
    SpiMaster third;
    CHECK(openS3(third, 2) == core_os::kOk);
}

RULE_CASE("S3-SPI-REFUSE")
{
    start(kS3);
    SpiMaster spi;
    CHECK(openS3(spi, 1) == kEspInvalidArg);
    CHECK(openS3(spi, 4) == kEspInvalidArg);
    CHECK(spi.open(2, 22, 11, 13, 1, 10'000'000) == kEspInvalidArg); // the S3 has no GPIO 22
    for (const uint32_t hz : {0U, 80'000'001U}) {
        CHECK(openS3(spi, 2, 1, hz) == core_os::kOk);
        CHECK(spi.add(0, 10, 0) == kEspInvalidArg);
        CHECK(spi.close() == 0);
    }
    CHECK(openS3(spi) == core_os::kOk);
    CHECK(spi.add(0, 22, 0) == kEspInvalidArg);
    CHECK(spi.add(0, 10, 0) == core_os::kOk);
}

RULE_CASE("S3-SPI-CLOCK")
{
    start(kS3);
    struct Rate {
        uint32_t asked;
        uint32_t actual;
    };
    for (const auto &[asked, actual] : {Rate{80'000'000, 80'000'000}, Rate{60'000'001, 80'000'000},
                                        Rate{60'000'000, 40'000'000}, Rate{40'000'000, 40'000'000},
                                        Rate{30'000'000, 26'666'000}, // 80 / 3, nearer than 40
                                        Rate{15'000'000, 16'000'000}, // 80 / 5, above: 80 / 6 is 13.3
                                        Rate{10'000'000, 10'000'000}, Rate{7'000'000, 7'272'000}, // 80 / 11
                                        Rate{533'000, 533'000}, Rate{100'000, 100'000}}) {
        CAPTURE(asked);
        SpiMaster spi;
        CHECK(openS3(spi, 2, 1, asked) == core_os::kOk);
        CHECK(spi.actualHz() == 0); // not known yet
        CHECK(spi.add(0, 10, 0) == core_os::kOk);
        CHECK(spi.actualHz() == actual);
    }
}

RULE_CASE("S3-SPI-TRANSFER")
{
    start(kS3);
    SpiMaster spi;
    CHECK(openS3(spi, 2, 2, 1'000'000) == core_os::kOk);
    CHECK(spi.add(0, 10, 0) == core_os::kOk);
    CHECK(spi.add(1, 9, 0) == core_os::kOk);
    checkTransfers(spi);
    CHECK_FALSE(queueAfterEnd(spi));
}

RULE_CASE("H723-SPI-UNIT")
{
    start(kH723);
    SpiMaster first;
    SpiMaster second;
    CHECK(openH723(first) == core_os::kOk);
    CHECK(openH723(first) == kEbusy); // open already
    CHECK(openH723(second) == kEbusy);
    CHECK(second.open(1, kPA5, kPA7, kPA6, 4, 10'000'000) == core_os::kOk);
    SpiMaster third;
    CHECK(third.open(3, kPC10, kPC12, kPC11, 1, 10'000'000) == -12); // no buffers for a third bus
    CHECK(first.close() == 0);
    CHECK(third.open(3, kPC10, kPC12, kPC11, 1, 10'000'000) == core_os::kOk);
}

RULE_CASE("H723-SPI-REFUSE")
{
    start(kH723);
    SpiMaster spi;
    CHECK(spi.open(6, kPB13, kPB15, kPB14, 1, 10'000'000) == kEinval);
    CHECK(spi.open(3, kPB13, kPB15, kPB14, 1, 10'000'000) == kEinval); // SPI2's pins
    CHECK(spi.open(2, kPB13, kPB14, kPB15, 1, 10'000'000) == kEinval); // MOSI and MISO swapped
    CHECK(spi.open(2, kPB13, kPB15, kPB14, 5, 10'000'000) == kEinval);
    CHECK(openH723(spi, 312'499) == kEinval); // below 80 MHz / 256
    CHECK(openH723(spi) == core_os::kOk);
    CHECK(spi.add(4, kPB12, 0) == kEinval);
    CHECK(spi.add(0, 255, 0) == kEinval);
    CHECK(spi.add(0, kPB12, 4) == kEinval);
    CHECK(spi.add(0, kPB12, 0) == core_os::kOk);
    CHECK(spi.add(0, kPD0, 0) == kEinval); // the slot is in use
    CHECK(spi.add(1, kPB12, 0) == kEbusy); // the pin is in use
    core_os::Err error = core_os::kOk;
    CHECK_FALSE(spi.queue(1, std::array<uint8_t, 4>{}, error));
    CHECK(error == kEinval);
    CHECK_FALSE(spi.queue(0, {}, error));
    CHECK(error == kEinval);
}

RULE_CASE("H723-SPI-CLOCK")
{
    start(kH723);
    struct Rate {
        uint32_t asked;
        uint32_t actual;
    };
    for (const auto &[asked, actual] : {Rate{80'000'000, 40'000'000}, Rate{39'999'999, 20'000'000},
                                        Rate{15'000'000, 10'000'000}, Rate{10'000'000, 10'000'000},
                                        Rate{9'999'999, 5'000'000}, Rate{312'500, 312'500}}) {
        CAPTURE(asked);
        SpiMaster spi;
        CHECK(openH723(spi, asked) == core_os::kOk);
        CHECK(spi.actualHz() == actual); // before any chip select
    }
}

RULE_CASE("H723-SPI-TRANSFER")
{
    start(kH723);
    SpiMaster spi;
    CHECK(openH723(spi, 1'000'000) == core_os::kOk); // 625 kHz
    CHECK(spi.add(0, kPB12, 0) == core_os::kOk);
    CHECK(spi.add(1, kPD0, 0) == core_os::kOk);
    checkTransfers(spi);
    CHECK(queueAfterEnd(spi)); // the driver starts over one that has ended, read or not
}

namespace {

namespace bus = defs::bus_spi;
namespace la = defs::link_aux;
namespace pwm = defs::actuator_aux_pwm_dir;
namespace quad = defs::feedback_aux_quadrature;
constexpr uint8_t kPid = defs::controller_cascade_pid::kTypeId;

/// One loop with bus.spi, a link.aux on its first chip select, and the aux's motor with its encoder under a
/// cascade_pid. The plant turns them.
struct Rig : module_test::CoreRig {
    const hw::Board &board;
    bool h723 = &board == &kH723;
    uint8_t unit = 2;

    static core::CoreConfig config(const hw::Board &board)
    {
        core::CoreConfig config;
        config.board = &board;
        return config;
    }

    explicit Rig(const hw::Board &main, uint8_t spi_mode = 0) : CoreRig(nullptr, config(main)), board(main)
    {
        core_os::native::setFirmwareVersion({0, 7, 1});
        const uint32_t node = defs::wiringRef(la::kTypeId, 0);
        // The pins and units of the aux board that goes with the main.
        const auto pin = [this](uint8_t s3, uint8_t f411) { return uint32_t{h723 ? f411 : s3}; };
        const std::vector<core::persist::StoredInstance> layout{
            module_test::storedLoop(20, true),
            {bus::kTypeId, 0, 0, "bus",
             {{bus::kSclk, h723 ? kPB13 : 12U}, {bus::kMosi, h723 ? kPB15 : 11U}, {bus::kMiso, h723 ? kPB14 : 13U},
              {bus::kCs0, h723 ? kPB12 : 10U}, {bus::kUnit, unit}, {bus::kSpiMode, spi_mode}}},
            {la::kTypeId, 0, 0, "aux0", {{la::kBus, defs::wiringRef(bus::kTypeId, 0)}, {la::kNodeId, 0}, {la::kTimeoutMs, 200}}},
            {pwm::kTypeId, 0, 0, "motor",
             {{pwm::kNode, node}, {pwm::kPwmPin, pin(1, hw::stm32Pin('A', 6))}, {pwm::kDirPin, pin(2, hw::stm32Pin('A', 5))},
              {pwm::kUnit, pin(0, 3)}}},
            {quad::kTypeId, 0, 0, "enc",
             {{quad::kNode, node}, {quad::kPinA, pin(6, hw::stm32Pin('B', 6))}, {quad::kPinB, pin(7, hw::stm32Pin('B', 7))},
              {quad::kUnit, pin(0, 4)}}},
            {kPid, 0, 0, "pid", {{1, defs::wiringRef(pwm::kTypeId, 0)}, {2, defs::wiringRef(quad::kTypeId, 0)}}}};
        REQUIRE(core::persist::saveConfig(store, 1, layout, {}).ok());
        module_test::boot(c, store, models::moduleTypes(), board);
        REQUIRE_FALSE(c.instancesFailed());
        constexpr std::array inputs{core::Ref{kPid, 0, 514}};
        module_test::commandGroup(c, inputs);
        REQUIRE(c.start().ok());
    }
    ~Rig() { core_os::native::setFirmwareVersion({}); }

    bool cyclic() const
    {
        return bits(la::kTypeId, la::kState) == static_cast<uint32_t>(mod_aux_link::LinkState::Cyclic);
    }
    int32_t count() const { return static_cast<int32_t>(bits(quad::kTypeId, quad::kCount)); }
    /// Ticks about every millisecond, with the aux motor at `duty`, until `done`.
    template <class Done>
    bool until(Done done, float duty = 0)
    {
        return real_clock::waitUntil(done, [&] {
            (void)module_test::sendCommand(c, std::span(&duty, 1));
            tick();
        });
    }

    /// One tick of the loop alone, with a plant thread beside it.
    void loop() { runLoops(); }

protected:
    void step() override
    {
        runLoops();
        models::stepPlant(0.005);
    }
};

} // namespace

TEST_CASE("link.aux over bus.spi reaches cyclic with the aux board of either main and drives its motor")
{
    for (const hw::Board *board : {&kS3, &kH723}) {
        start(*board);
        Rig rig(*board);
        CAPTURE(rig.h723);
        REQUIRE(rig.until([&] { return rig.cyclic() && !rig.c.blocksArm(); }));
        CHECK(rig.bits(la::kTypeId, la::kMcu) == (rig.h723 ? 2U : 1U)); // an F411 or an S3
        CHECK(rig.bits(bus::kTypeId, bus::kActualClockHz) == 10'000'000U);
        rig.arm();
        CHECK(rig.until([&] { return rig.count() > 500; }, 0.5F));
        CHECK(rig.until([&] { return rig.count() < 0; }, -0.5F));
        rig.c.disarm();
        CHECK(core_os::realtimeViolations() == 0);
    }
}

TEST_CASE("an unplugged SPI aux is a lost link, and a replugged one starts afresh")
{
    for (const hw::Board *board : {&kS3, &kH723}) {
        start(*board);
        CHECK_FALSE(vdev::spi::plugAux(2, 4, false));
        CHECK(vdev::spi::plugAux(3, 3, false) == (board == &kH723)); // the S3's unit 3 has three chip selects
        (void)vdev::spi::plugAux(3, 3, true);
        CHECK_FALSE(vdev::spi::plugAux(board == &kS3 ? 1 : 6, 0, false));
        REQUIRE(vdev::spi::plugAux(2, 0, false)); // before the layout has the bus
        Rig rig(*board);
        CHECK_FALSE(rig.cyclic());
        rig.tick(50);
        mod_bus::sim::SimChannelState state;
        CHECK_FALSE(vdev::spi::simChannel(2, 0, 0, state));
        REQUIRE(vdev::spi::plugAux(2, 0, true));
        REQUIRE(rig.until([&] { return rig.cyclic() && !rig.c.blocksArm(); }));
        rig.arm();
        CHECK(rig.until([&] { return rig.count() > 100; }, 0.5F));

        REQUIRE(vdev::spi::plugAux(2, 0, false));
        CHECK(rig.until([&] { return !rig.cyclic() && rig.c.armStatus() != core::ArmStatus::Armed; }, 0.5F));
        CHECK_FALSE(vdev::spi::simChannel(2, 0, 0, state));
        CHECK_FALSE(rig.c.arm().ok());

        REQUIRE(vdev::spi::plugAux(2, 0, true));
        CHECK(rig.until([&] { return rig.cyclic(); }));
        REQUIRE(vdev::spi::simChannel(2, 0, 0, state));
        CHECK(state.motor_magnitude == 0);
        rig.tick(3);
        rig.c.monitor(core_os::nowUs());
        (void)rig.c.acknowledgeFault();
        REQUIRE(rig.until([&] { return rig.cyclic() && !rig.c.blocksArm(); }));
        rig.arm();
        CHECK(rig.until([&, from = rig.count()] { return rig.count() > from + 100; }, 0.5F));
    }
}

TEST_CASE("an SPI aux doesn't understand a bus in another mode than its own")
{
    start(kS3);
    Rig rig(kS3, 1);
    rig.tick(50);
    CHECK_FALSE(rig.cyclic());
}

TEST_CASE("loop, monitor, plant and scenario use the models at the same time")
{
    // What a thread sanitizer build looks for: each of them has its own thread in vdev.
    for (const hw::Board *board : {&kS3, &kH723}) {
        start(*board);
        const bool h723 = board == &kH723;
        core_os::Err err = core_os::kOk;
        const auto motor = h723 ? mod_motor::hw::openPwmDir(3, hw::stm32Pin('B', 0), hw::stm32Pin('C', 0), 20000, err)
                                : mod_motor::hw::openPwmDir(0, 4, 5, 20000, err);
        const auto encoder = h723 ? mod_motor::hw::openQuadrature(1, hw::stm32Pin('E', 9), hw::stm32Pin('A', 9), true, 0, err)
                                  : mod_motor::hw::openQuadrature(0, 6, 7, true, 0, err);
        const auto servo = h723 ? mod_servo::hw::openServoPwm(2, hw::kNoUnit, hw::stm32Pin('B', 10), 50, err)
                                : mod_servo::hw::openServoPwm(0, 0, 8, 50, err);
        REQUIRE((motor && encoder && servo));
        Rig rig(*board);
        std::atomic<bool> done{false};
        std::thread monitor([&] {
            while (!done.load()) {
                (void)motor->forceLow();
                (void)servo->stop();
            }
        });
        const models::MotorPlant plant;
        std::thread scenario([&] {
            for (uint16_t n = 0; !done.load(); ++n) {
                (void)vdev::spi::plugAux(2, 0, n % 8U != 0U);
                (void)models::attachMotor(0, n % 2U == 0U);
                (void)models::setEncoderNoise(n % 3U, n);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
        for (int n = 0; n < 300; ++n) {
            mod_motor::hw::QuadratureSample sample;
            (void)motor->write(static_cast<float>(n % 3 - 1));
            (void)motor->releaseForce();
            (void)encoder->read(sample);
            (void)servo->writeDuty(1000);
            rig.loop();
            std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
        done.store(true);
        monitor.join();
        scenario.join();
        (void)vdev::spi::plugAux(2, 0, true);
    }
}
