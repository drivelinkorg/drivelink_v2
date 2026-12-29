// vdev's hardware models (host/vdev/README.md, "Models by board"): each rule of a model has a
// case here that fails without it. The expected values come from the drivers' sources, which the
// models name, never from a model's own output.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "board_models.hpp"
#include "bus_master/gpio.hpp"
#include "bus_master/i2c.hpp"
#include "core_os/realtime.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "i2c_master_sim.hpp"
#include "mod_motor/hardware.hpp"
#include "mod_servo/hardware.hpp"
#include "model_rules.hpp"
#include "module_catalog/module_types.hpp"
#include "motor_axes.hpp"
#include "motor_hw_sim.hpp"
#include "motor_plant.hpp"
#include "servo_hw_sim.hpp"
#include "stm32_timers_sim.hpp"

namespace {

namespace hw = drivelink::hwcaps;
namespace models = vdev::models;

const hw::Board &kS3 = hw::kBoardEsp32s3Devkit;
const hw::Board &kH723 = hw::kBoardWeactMiniStm32h723;

/// The rules that a case tests: each RULE_CASE adds its id when the program starts.
std::set<std::string_view> &testedRules()
{
    static std::set<std::string_view> ids;
    return ids;
}

// A test of the rule `id` of model_rules.hpp.
#define RULE_CASE(id) RULE_CASE_AT(id, __LINE__)
#define RULE_CASE_AT(id, line) RULE_CASE_LINE(id, line)
#define RULE_CASE_LINE(id, line)                                                                                       \
    const bool g_rule_##line = testedRules().insert(id).second;                                                        \
    TEST_CASE("rule " id)

// ESP-IDF's codes and the STM32 drivers' errno values, written out: a model's own table is not
// what it is compared with.
constexpr core_os::Err kEspInvalidArg = 0x102;
constexpr core_os::Err kEspInvalidState = 0x103;
constexpr core_os::Err kEinval = -22;
constexpr core_os::Err kEbusy = -16;

// H723 pins with their timer channels (RM0468's alternate functions; docs/bench.example.toml).
constexpr uint8_t kPA0 = hw::stm32Pin('A', 0);   // TIM2 CH1
constexpr uint8_t kPA1 = hw::stm32Pin('A', 1);   // TIM2 CH2
constexpr uint8_t kPA2 = hw::stm32Pin('A', 2);   // TIM5 CH3
constexpr uint8_t kPA9 = hw::stm32Pin('A', 9);   // TIM1 CH2
constexpr uint8_t kPA10 = hw::stm32Pin('A', 10); // TIM1 CH3
constexpr uint8_t kPB0 = hw::stm32Pin('B', 0);   // TIM3 CH3
constexpr uint8_t kPB1 = hw::stm32Pin('B', 1);   // TIM3 CH4
constexpr uint8_t kPB5 = hw::stm32Pin('B', 5);   // TIM3 CH2
constexpr uint8_t kPB10 = hw::stm32Pin('B', 10); // TIM2 CH3
constexpr uint8_t kPC0 = hw::stm32Pin('C', 0);   // no timer
constexpr uint8_t kPC1 = hw::stm32Pin('C', 1);   // no timer
constexpr uint8_t kPE9 = hw::stm32Pin('E', 9);   // TIM1 CH1

/// What an open gave: the hardware, or null and the driver's error.
template <class Seam>
struct Opened {
    std::unique_ptr<Seam> hw;
    core_os::Err err = core_os::kOk;
};
using Motor = Opened<mod_motor::hw::PwmDirOutput>;
using Encoder = Opened<mod_motor::hw::QuadratureCounter>;
using Servo = Opened<mod_servo::hw::ServoOutput>;

/// Calls a factory of a driver seam, whose last argument is the error.
template <class Factory, class... Args>
auto openWith(Factory *factory, Args... args)
{
    core_os::Err err = core_os::kOk;
    auto seam = factory(args..., err);
    CHECK((seam != nullptr) == (err == core_os::kOk));
    return Opened<typename decltype(seam)::element_type>{std::move(seam), err};
}

Motor motor(uint8_t unit, uint8_t pwm, uint8_t dir, uint32_t hz = 20000)
{
    return openWith(mod_motor::hw::openPwmDir, unit, pwm, dir, hz);
}
Encoder encoder(uint8_t unit, uint8_t a, uint8_t b, uint16_t glitch_ns = 0)
{
    return openWith(mod_motor::hw::openQuadrature, unit, a, b, true, glitch_ns);
}
Servo servo(uint8_t unit, uint8_t timer, uint8_t pin, uint16_t hz = 50)
{
    return openWith(mod_servo::hw::openServoPwm, unit, timer, pin, hz);
}

int32_t count(const Encoder &e)
{
    mod_motor::hw::QuadratureSample sample;
    CHECK(e.hw->read(sample) == core_os::kOk);
    CHECK(sample.fresh);
    return sample.count;
}

/// The first motor, encoder and servo of a board, on units and pins that go together.
Motor firstMotor(const hw::Board &board) { return &board == &kH723 ? motor(3, kPB0, kPC0) : motor(0, 4, 5); }
Encoder firstEncoder(const hw::Board &board) { return &board == &kH723 ? encoder(1, kPE9, kPA9) : encoder(0, 6, 7); }
Servo firstServo(const hw::Board &board)
{
    return &board == &kH723 ? servo(2, hw::kNoUnit, kPB10) : servo(0, 0, 8);
}

/// A board that has just started.
void start(const hw::Board &board)
{
    models::setBoard(board);
    models::newBoot();
    (void)models::attachMotor(std::nullopt, true);
    (void)models::setEncoderNoise(0, 0);
}

} // namespace

TEST_CASE("every rule of the models has a test")
{
    for (const models::ModelRule &rule : models::kModelRules) {
        CAPTURE(std::string(rule.id));
        CHECK(testedRules().contains(rule.id));
        CHECK_FALSE(rule.source.empty());
    }
    CHECK(testedRules().size() == models::kModelRules.size());
}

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

// -- Motor --------------------------------------------------------------------

RULE_CASE("S3-MOTOR-UNIT")
{
    start(kS3);
    auto first = motor(5, 4, 5);
    CHECK(first.err == core_os::kOk);
    CHECK(motor(5, 6, 7).err == kEspInvalidState);
    CHECK(motor(4, 6, 7).err == core_os::kOk);
    first.hw.reset();
    CHECK(motor(5, 6, 7).err == core_os::kOk); // free again
}

RULE_CASE("S3-MOTOR-REFUSE")
{
    start(kS3);
    CHECK(motor(6, 4, 5).err == kEspInvalidArg);
    CHECK(motor(hw::kNoUnit, 4, 5).err == kEspInvalidArg);
    CHECK(motor(0, 22, 5).err == kEspInvalidArg); // the S3 has no GPIO 22
    CHECK(motor(0, 4, 22).err == kEspInvalidArg);
    CHECK(motor(0, 4, 4).err == kEspInvalidArg);
    CHECK(motor(0, 4, 5, 0).err == kEspInvalidArg);
    CHECK(motor(0, 4, 5, 10'000'001).err == kEspInvalidArg);
    CHECK(motor(0, 4, 5, 152).err == kEspInvalidArg); // 65789 ticks
    CHECK(motor(0, 4, 5, 153).err == core_os::kOk);   // 65359 ticks, and nothing above kept the unit
}

RULE_CASE("S3-MOTOR-TIMERS")
{
    start(kS3);
    const auto a = motor(0, 4, 5, 20000);
    const auto b = motor(1, 6, 7, 1000);
    CHECK(a.err == core_os::kOk);
    CHECK(b.err == core_os::kOk);
    CHECK(models::mcpwmOutput(0).period() == 500);
    CHECK(models::mcpwmOutput(1).period() == 10000);
}

RULE_CASE("S3-MOTOR-DUTY")
{
    start(kS3);
    const auto m = motor(0, 4, 5, 20000); // 500 ticks
    const auto compareOf = [&](float duty) {
        CHECK(m.hw->write(duty) == core_os::kOk);
        return models::mcpwmOutput(0).compare();
    };
    CHECK(compareOf(0.5F) == 250);
    CHECK(compareOf(0.5019F) == 250); // 250.95
    CHECK(compareOf(-0.0019F) == 0);  // 0.95
    CHECK(compareOf(1.0F) == 500);
    CHECK(compareOf(-3.0F) == 500);
    CHECK(compareOf(std::numeric_limits<float>::quiet_NaN()) == 0);
    CHECK(compareOf(1.0F) == 500);
    CHECK(m.hw->releaseForce() == core_os::kOk);
    CHECK(models::mcpwmOutput(0).high() == 1.0);
}

RULE_CASE("S3-MOTOR-DIR")
{
    start(kS3);
    const auto m = motor(0, 4, 5, 20000);
    const auto reverse = [] { return models::pinLevel(5).load(); };
    CHECK_FALSE(reverse());
    CHECK(m.hw->write(-0.0019F) == core_os::kOk); // less than one tick
    CHECK_FALSE(reverse());
    CHECK(m.hw->write(-0.5F) == core_os::kOk);
    CHECK(reverse());
    CHECK(m.hw->write(0.0F) == core_os::kOk);
    CHECK(reverse()); // stays
    CHECK(m.hw->write(0.5F) == core_os::kOk);
    CHECK_FALSE(reverse());
}

RULE_CASE("H723-MOTOR-UNIT")
{
    start(kH723);
    auto a = motor(3, kPB0, kPC0, 20000); // TIM3 CH3
    CHECK(a.err == core_os::kOk);
    CHECK(motor(3, kPB0, kPC1, 20000).err == kEbusy); // the channel is taken
    CHECK(motor(3, kPB1, kPC1, 10000).err == kEbusy); // TIM3 runs at 20 kHz
    CHECK(motor(3, kPB1, kPC1, 20000).err == core_os::kOk);
    CHECK(motor(5, kPA2, kPC1).err == kEbusy); // the board's own timer
    {
        const auto enc = encoder(2, kPA0, kPA1);
        CHECK(enc.err == core_os::kOk);
        CHECK(motor(2, kPB10, kPC1).err == kEbusy);
    }
    CHECK(motor(2, kPB10, kPC1).err == core_os::kOk);
    a.hw.reset();
    CHECK(motor(3, kPB1, kPC1, 10000).err == core_os::kOk); // the last channel freed the timer
}

RULE_CASE("H723-MOTOR-REFUSE")
{
    start(kH723);
    CHECK(motor(4, kPB0, kPC0).err == kEinval); // PB0 isn't on TIM4
    CHECK(motor(hw::kNoUnit, kPB0, kPC0).err == kEinval);
    CHECK(motor(3, kPC0, kPC1).err == kEinval); // no timer at all
    CHECK(motor(3, kPB0, 255).err == kEinval);
    CHECK(motor(3, kPB0, kPB0).err == kEinval);
    CHECK(motor(3, kPB0, kPC0, 0).err == kEinval);
    CHECK(motor(3, kPB0, kPC0, 120'000'001).err == kEinval); // above half of 240 MHz
    CHECK(motor(3, kPB0, kPC0, 1).err == core_os::kOk);      // unlike the S3
}

RULE_CASE("H723-MOTOR-DUTY")
{
    start(kH723);
    const auto m = motor(3, kPB0, kPC0, 20000); // 240 MHz: 12000 counts
    const models::PwmOutput &out = models::stm32PwmOutput(3, 3);
    CHECK(out.period() == 12000);
    const auto compareOf = [&](float duty) {
        CHECK(m.hw->write(duty) == core_os::kOk);
        return out.compare();
    };
    CHECK(compareOf(0.5F) == 6000);
    CHECK(compareOf(0.500054F) == 6001); // 6000.65
    CHECK(compareOf(-0.00005F) == 1);    // 0.6
    CHECK(compareOf(-1.0F) == 12000);
    CHECK(compareOf(std::numeric_limits<float>::infinity()) == 0);
    CHECK(m.hw->write(1.0F) == core_os::kOk);
    CHECK(m.hw->releaseForce() == core_os::kOk);
    CHECK(out.high() == 1.0);
}

RULE_CASE("H723-MOTOR-DIR")
{
    start(kH723);
    const auto m = motor(3, kPB0, kPC0, 20000);
    const auto reverse = [] { return models::pinLevel(kPC0).load(); };
    CHECK_FALSE(reverse());
    CHECK(m.hw->write(-0.00001F) == core_os::kOk); // 0.12 counts
    CHECK(models::stm32PwmOutput(3, 3).compare() == 0);
    CHECK(reverse());
    CHECK(m.hw->write(0.0F) == core_os::kOk);
    CHECK(m.hw->write(std::numeric_limits<float>::quiet_NaN()) == core_os::kOk);
    CHECK(reverse());
    CHECK(m.hw->write(0.1F) == core_os::kOk);
    CHECK_FALSE(reverse());
}

namespace {
/// Two motors: the force of one, and what it does to the other.
void checkForce(const Motor &m, const models::PwmOutput &out, const Motor &other, const models::PwmOutput &other_out)
{
    CHECK(m.hw->write(0.5F) == core_os::kOk);
    CHECK(out.high() == 0.0); // created forced low
    CHECK(m.hw->releaseForce() == core_os::kOk);
    CHECK(out.high() == doctest::Approx(0.5));
    CHECK(m.hw->forceLow() == core_os::kOk);
    CHECK(m.hw->write(-0.25F) == core_os::kOk);
    CHECK(out.high() == 0.0);
    CHECK(other.hw->write(0.5F) == core_os::kOk);
    CHECK(other.hw->releaseForce() == core_os::kOk);
    CHECK(out.high() == 0.0);
    CHECK(m.hw->releaseForce() == core_os::kOk);
    CHECK(out.high() == doctest::Approx(0.25)); // the last write
    CHECK(models::motorAt(0).drive() == doctest::Approx(-0.25));
    CHECK(m.hw->forceLow() == core_os::kOk);
    CHECK(other_out.high() == doctest::Approx(0.5));
}
} // namespace

RULE_CASE("S3-MOTOR-FORCE")
{
    start(kS3);
    auto a = motor(0, 4, 5);
    auto b = motor(1, 6, 7);
    checkForce(a, models::mcpwmOutput(0), b, models::mcpwmOutput(1));
    b.hw.reset();
    CHECK(models::mcpwmOutput(1).high() == 0.0);
}

RULE_CASE("H723-MOTOR-FORCE")
{
    start(kH723);
    auto a = motor(3, kPB0, kPC0); // both on TIM3
    auto b = motor(3, kPB1, kPC1);
    checkForce(a, models::stm32PwmOutput(3, 3), b, models::stm32PwmOutput(3, 4));
    b.hw.reset();
    CHECK(models::stm32PwmOutput(3, 4).high() == 0.0);
}

// -- Encoder ------------------------------------------------------------------

RULE_CASE("S3-ENCODER-UNIT")
{
    start(kS3);
    auto first = encoder(3, 4, 5);
    CHECK(first.err == core_os::kOk);
    CHECK(encoder(3, 6, 7).err == kEspInvalidState);
    first.hw.reset();
    CHECK(encoder(3, 6, 7).err == core_os::kOk);
}

RULE_CASE("S3-ENCODER-REFUSE")
{
    start(kS3);
    CHECK(encoder(4, 4, 5).err == kEspInvalidArg);
    CHECK(encoder(0, 22, 5).err == kEspInvalidArg);
    CHECK(encoder(0, 4, 22).err == kEspInvalidArg);
    CHECK(encoder(0, 4, 4).err == kEspInvalidArg);
    CHECK(encoder(0, 4, 5, 12800).err == kEspInvalidArg); // 1024 ticks
    CHECK(encoder(0, 4, 5, 12799).err == core_os::kOk);   // 1023, and nothing above kept the unit
}

RULE_CASE("S3-ENCODER-COUNT")
{
    start(kS3);
    models::shaftAt(0) = 1234;
    auto e = encoder(2, 4, 5);
    CHECK(count(e) == 0); // from the open
    models::shaftAt(0) += 100'000;
    CHECK(count(e) == 100'000); // in one step
    models::shaftAt(0) -= 300'000;
    CHECK(count(e) == -200'000);
}

RULE_CASE("S3-ENCODER-FILTER")
{
    start(kS3);
    for (const uint16_t ns : std::to_array<uint16_t>({0, 1, 12, 13, 1000, 3734, 10000})) {
        CAPTURE(ns);
        const auto e = encoder(0, 4, 5, ns);
        CHECK(e.err == core_os::kOk);
        uint32_t applied = 77;
        CHECK_FALSE(e.hw->glitchCapped(applied));
        CHECK(applied == 77);
    }
}

RULE_CASE("H723-ENCODER-UNIT")
{
    start(kH723);
    {
        const auto m = motor(2, kPB10, kPC0); // TIM2 CH3
        CHECK(encoder(2, kPA0, kPA1).err == kEbusy);
    }
    auto e = encoder(2, kPA0, kPA1);
    CHECK(e.err == core_os::kOk);
    CHECK(encoder(2, kPA0, kPA1).err == kEbusy);
    CHECK(encoder(5, kPA0, kPA1).err == kEbusy); // the board's own timer
    e.hw.reset();
    CHECK(encoder(2, kPA0, kPA1).err == core_os::kOk);
}

RULE_CASE("H723-ENCODER-REFUSE")
{
    start(kH723);
    CHECK(encoder(3, kPA0, kPA1).err == kEinval); // TIM2's and TIM5's pins
    CHECK(encoder(1, kPE9, kPA10).err == kEinval); // CH3 can't be an encoder's
    CHECK(encoder(1, kPE9, kPE9).err == kEinval);
    CHECK(encoder(hw::kNoUnit, kPE9, kPA9).err == kEinval);
    // Either order counts the same way.
    for (const bool swapped : {false, true}) {
        CAPTURE(swapped);
        auto e = swapped ? encoder(1, kPA9, kPE9) : encoder(1, kPE9, kPA9);
        CHECK(e.err == core_os::kOk);
        models::shaftAt(0) += 1000;
        CHECK(count(e) == 1000);
        models::shaftAt(0) -= 1500;
        CHECK(count(e) == -500);
    }
}

RULE_CASE("H723-ENCODER-COUNT")
{
    start(kH723);
    auto narrow = encoder(1, kPE9, kPA9); // 16 bits
    auto wide = encoder(2, kPA0, kPA1);   // TIM2, 32 bits
    auto &first = models::shaftAt(0);
    auto &second = models::shaftAt(1);
    for (int read = 1; read <= 4; ++read) { // past 16 bits, in steps that it can follow
        first += 32767;
        CHECK(count(narrow) == read * 32767);
    }
    first += 32768; // one more than that
    CHECK(count(narrow) == 4 * 32767 - 32768);
    second += 32768;
    CHECK(count(wide) == 32768);
    second -= 5'000'000;
    CHECK(count(wide) == 32768 - 5'000'000);
}

RULE_CASE("H723-ENCODER-FILTER")
{
    start(kH723);
    for (const uint16_t ns : std::to_array<uint16_t>({0, 1000, 3733})) {
        CAPTURE(ns);
        uint32_t applied = 77;
        CHECK_FALSE(encoder(1, kPE9, kPA9, ns).hw->glitchCapped(applied));
    }
    for (const uint16_t ns : std::to_array<uint16_t>({3734, 10000})) {
        CAPTURE(ns);
        uint32_t applied = 0;
        CHECK(encoder(1, kPE9, kPA9, ns).hw->glitchCapped(applied));
        CHECK(applied == 3733); // 896 counts of 240 MHz
    }
}

// -- Servo --------------------------------------------------------------------

RULE_CASE("S3-SERVO-UNIT")
{
    start(kS3);
    auto a = servo(7, 3, 4, 50);
    CHECK(a.err == core_os::kOk);
    CHECK(servo(7, 2, 5, 50).err == kEspInvalidState);  // the channel
    CHECK(servo(6, 3, 5, 100).err == kEspInvalidState); // the timer's frequency
    const auto b = servo(6, 3, 5, 50);
    CHECK(b.err == core_os::kOk);
    a.hw.reset();
    CHECK(servo(7, 3, 4, 100).err == kEspInvalidState); // b still runs on it
}

RULE_CASE("S3-SERVO-REFUSE")
{
    start(kS3);
    CHECK(servo(8, 0, 4).err == kEspInvalidArg);
    CHECK(servo(0, 4, 4).err == kEspInvalidArg);
    CHECK(servo(0, hw::kNoUnit, 4).err == kEspInvalidArg);
    CHECK(servo(0, 0, 22).err == kEspInvalidArg);
    CHECK(servo(0, 0, 4, 49).err == kEspInvalidArg);
    CHECK(servo(0, 0, 4, 334).err == kEspInvalidArg);
    const auto a = servo(0, 0, 4, 333);
    CHECK(a.err == core_os::kOk);
    CHECK(servo(1, 1, 4, 333).err == kEspInvalidArg); // the pin has a servo
}

RULE_CASE("S3-SERVO-DUTY")
{
    start(kS3);
    const auto s = servo(0, 0, 4);
    CHECK(s.hw->resolutionBits() == 14);
    CHECK(s.hw->writeDuty(16383) == core_os::kOk);
    CHECK(models::ledcOutput(0).high() == doctest::Approx(16383.0 / 16384.0));
    CHECK(s.hw->writeDuty(16384) == kEspInvalidArg);
    CHECK(models::ledcOutput(0).compare() == 16383);
}

RULE_CASE("H723-SERVO-UNIT")
{
    start(kH723);
    const auto s = servo(3, hw::kNoUnit, kPB0, 200); // TIM3 CH3
    CHECK(s.err == core_os::kOk);
    CHECK(motor(3, kPB1, kPC1, 20000).err == kEbusy);
    CHECK(motor(3, kPB0, kPC1, 200).err == kEbusy);
    const auto m = motor(3, kPB1, kPC1, 200);
    CHECK(m.err == core_os::kOk);
    CHECK(servo(3, hw::kNoUnit, kPB5, 50).err == kEbusy);
    CHECK(servo(3, hw::kNoUnit, kPB5, 200).err == core_os::kOk);
}

RULE_CASE("H723-SERVO-REFUSE")
{
    start(kH723);
    CHECK(servo(3, 0, kPB0).err == kEinval);
    CHECK(servo(4, hw::kNoUnit, kPB0).err == kEinval);
    CHECK(servo(3, hw::kNoUnit, kPC0).err == kEinval);
    CHECK(servo(3, hw::kNoUnit, kPB0).err == core_os::kOk);
}

RULE_CASE("H723-SERVO-DUTY")
{
    start(kH723);
    const auto s = servo(3, hw::kNoUnit, kPB0, 50);
    CHECK(s.hw->resolutionBits() == 16);
    // 240 MHz / 50 Hz = 4.8 million counts: a divider of 74 is the first that fits 16 bits.
    const models::PwmOutput &out = models::stm32PwmOutput(3, 3);
    CHECK(out.period() == 64865);
    CHECK(s.hw->writeDuty(0x8000) == core_os::kOk);
    CHECK(out.compare() == 32433); // 32432.5
    CHECK(s.hw->writeDuty(4915) == core_os::kOk); // 1.5 ms
    CHECK(out.compare() == 4865);                  // 4864.7
}

namespace {
void checkStop(const Servo &s, const models::PwmOutput &out, uint32_t half)
{
    CHECK(out.isOpen());
    CHECK(out.high() == 0.0);
    CHECK(s.hw->writeDuty(half) == core_os::kOk);
    CHECK(out.high() == doctest::Approx(0.5));
    CHECK(s.hw->stop() == core_os::kOk);
    CHECK(out.high() == 0.0);
    CHECK(s.hw->stop() == core_os::kOk);
    CHECK(s.hw->writeDuty(half) == core_os::kOk);
    CHECK(out.high() == doctest::Approx(0.5));
}
} // namespace

RULE_CASE("S3-SERVO-STOP")
{
    start(kS3);
    checkStop(servo(0, 0, 4), models::ledcOutput(0), 8192);
    CHECK_FALSE(models::ledcOutput(0).isOpen());
}

RULE_CASE("H723-SERVO-STOP")
{
    start(kH723);
    checkStop(servo(3, hw::kNoUnit, kPB0), models::stm32PwmOutput(3, 3), 32768);
    CHECK_FALSE(models::stm32PwmOutput(3, 3).isOpen());
}

// -- Both ---------------------------------------------------------------------

TEST_CASE("the outputs and counters do nothing on their real-time paths that a loop may not do")
{
    for (const hw::Board *board : {&kS3, &kH723}) {
        start(*board);
        const auto m = firstMotor(*board);
        const auto e = firstEncoder(*board);
        const auto s = firstServo(*board);
        const auto before = core_os::realtimeViolations();
        {
            const core_os::RealtimeScope realtime(true);
            mod_motor::hw::QuadratureSample sample;
            (void)m.hw->write(0.5F);
            (void)m.hw->releaseForce();
            (void)m.hw->forceLow();
            (void)e.hw->read(sample);
            (void)s.hw->writeDuty(100);
            (void)s.hw->stop();
        }
        CHECK(core_os::realtimeViolations() == before);
    }
}

TEST_CASE("motors and encoders keep their place within one boot")
{
    start(kS3);
    auto first = motor(3, 4, 5);
    const auto second = motor(1, 6, 7);
    CHECK(models::motorAt(0).pwm == &models::mcpwmOutput(3));
    CHECK(models::motorAt(1).pwm == &models::mcpwmOutput(1));
    CHECK(models::motorAt(2).pwm == nullptr);
    first.hw.reset();
    CHECK(models::motorAt(1).pwm == &models::mcpwmOutput(1)); // a closed motor leaves no gap to fill
    first = motor(3, 4, 5);
    CHECK(models::motorAt(0).pwm == &models::mcpwmOutput(3));

    models::newBoot();
    CHECK(models::motorAt(0).pwm == nullptr);
    const auto third = motor(2, 8, 9);
    CHECK(models::motorAt(0).pwm == &models::mcpwmOutput(2));
}

// -- The plant ----------------------------------------------------------------

namespace {

/// Steps of 1 ms, like the plant's thread.
void run(double seconds)
{
    for (int ms = 0; ms < static_cast<int>(std::lround(seconds * 1000.0)); ++ms) { models::stepPlant(0.001); }
}

void drive(const Motor &m, float duty)
{
    CHECK(m.hw->write(duty) == core_os::kOk);
    CHECK(m.hw->releaseForce() == core_os::kOk);
}

/// Counts in the next second.
int32_t countsIn1s(const Encoder &e)
{
    const int32_t before = count(e);
    run(1.0);
    return count(e) - before;
}

} // namespace

TEST_CASE("plant: a motor reaches the speed of its duty with a time constant of 0.1 s")
{
    models::PlantMotor motor;
    for (int ms = 0; ms < 100; ++ms) { motor.step(1.0, 0.001); }
    // 1 - (1 - 0.001 / 0.1)^100 = 63.4 % after one time constant.
    CHECK(motor.velocity == doctest::Approx(2880.0 * 0.634).epsilon(0.001));
    for (int ms = 0; ms < 900; ++ms) { motor.step(1.0, 0.001); }
    CHECK(motor.velocity == doctest::Approx(2880.0).epsilon(0.001));
    // A step longer than the time constant doesn't overshoot.
    motor.step(-0.5, 1.0);
    CHECK(motor.velocity == doctest::Approx(-1440.0));
}

TEST_CASE("plant: the main's encoder follows its motor, its direction and its force on both boards")
{
    for (const hw::Board *board : {&kS3, &kH723}) {
        start(*board);
        const auto m = firstMotor(*board);
        const auto e = firstEncoder(*board);
        CHECK(m.hw->write(0.5F) == core_os::kOk);
        CHECK(countsIn1s(e) == 0); // still forced low
        drive(m, 0.5F);
        run(1.0);
        CHECK(countsIn1s(e) == doctest::Approx(1440).epsilon(0.002));
        drive(m, -0.25F);
        run(1.0);
        CHECK(countsIn1s(e) == doctest::Approx(-720).epsilon(0.002));
        CHECK(m.hw->forceLow() == core_os::kOk);
        run(1.0);
        CHECK(countsIn1s(e) == 0);
    }
}

TEST_CASE("plant: the k-th encoder follows the k-th motor in the order in which they opened")
{
    start(kS3);
    const auto lone = encoder(0, 4, 5); // opened before any motor
    CHECK(countsIn1s(lone) == 0);
    auto first = motor(2, 6, 7);
    const auto second = motor(1, 8, 9);
    const auto other = encoder(3, 10, 11);
    const auto spare = encoder(2, 12, 13); // a third encoder has no motor
    drive(first, 0.5F);
    drive(second, -0.5F);
    run(1.0);
    CHECK(countsIn1s(lone) == doctest::Approx(1440).epsilon(0.002));
    CHECK(countsIn1s(other) == doctest::Approx(-1440).epsilon(0.002));
    CHECK(countsIn1s(spare) == 0);

    first.hw.reset(); // its encoder keeps the place, and stops
    run(1.0);
    CHECK(countsIn1s(lone) == 0);
    CHECK(countsIn1s(other) == doctest::Approx(-1440).epsilon(0.002));
}

TEST_CASE("plant: a detached motor turns nothing until it is attached again, also over a reboot")
{
    models::setBoard(kS3);
    models::newBoot();
    CHECK(models::attachMotor(0, false)); // before there is a motor
    CHECK_FALSE(models::attachMotor(models::kMaxAxes, false));
    models::newBoot();
    const auto a = motor(0, 4, 5);
    const auto b = motor(1, 6, 7);
    const auto ea = encoder(0, 8, 9);
    const auto eb = encoder(1, 10, 11);
    drive(a, 1.0F);
    drive(b, 1.0F);
    run(1.0);
    CHECK(count(ea) == 0);
    CHECK(countsIn1s(eb) == doctest::Approx(2880).epsilon(0.002));
    CHECK(models::attachMotor(0, true));
    models::stepPlant(0.001);
    CHECK(count(ea) == 0); // from rest: 0.03 counts
    run(1.0);
    CHECK(countsIn1s(ea) == doctest::Approx(2880).epsilon(0.002));
    CHECK(models::attachMotor(std::nullopt, false));
    CHECK(countsIn1s(ea) == 0);
    CHECK(countsIn1s(eb) == 0);
}

TEST_CASE("plant: the same seed gives the same encoder noise, within its bound")
{
    const auto readings = [](uint32_t counts, uint16_t seed, bool attached) {
        start(kS3);
        CHECK(models::setEncoderNoise(counts, seed));
        CHECK(models::attachMotor(0, attached));
        const auto m = motor(0, 4, 5);
        const auto e = encoder(0, 8, 9);
        std::vector<int32_t> all;
        for (int i = 0; i < 200; ++i) { all.push_back(count(e)); }
        return all;
    };
    const auto noisy = readings(3, 7, true);
    CHECK(std::ranges::min(noisy) == -3);
    CHECK(std::ranges::max(noisy) == 3);
    CHECK(readings(3, 7, true) == noisy);
    CHECK(readings(3, 8, true) != noisy);
    CHECK(readings(0, 7, true) == std::vector<int32_t>(200, 0));
    CHECK(readings(3, 7, false) == std::vector<int32_t>(200, 0)); // no motor turns it
    CHECK(models::setEncoderNoise(models::kMaxNoiseCounts, 1));
    CHECK_FALSE(models::setEncoderNoise(models::kMaxNoiseCounts + 1U, 1));
}

// -- bus.i2c ------------------------------------------------------------------

namespace {

using bus_master::I2cFailure;
using bus_master::I2cMaster;
constexpr uint8_t kPB8 = hw::stm32Pin('B', 8); // I2C1 SCL
constexpr uint8_t kPB9 = hw::stm32Pin('B', 9); // I2C1 SDA
constexpr uint8_t kBno055 = 0x28;

/// A master with the first simulated sensor on its unit.
struct SensorBus {
    I2cMaster master;
    I2cMaster::Device device;
    bus_master::I2cDriverCounts counts;
    uint8_t unit;

    explicit SensorBus(const hw::Board &board) : unit(&board == &kH723 ? 1 : 0)
    {
        CHECK((unit == 1 ? master.open(1, kPB9, kPB8) : master.open(0, 4, 5)) == core_os::kOk);
        CHECK(master.add(device, kBno055, 400'000) == core_os::kOk);
    }
    core_os::Err read()
    {
        constexpr std::array<uint8_t, 1> kChipId{0};
        std::array<uint8_t, 1> value{};
        const core_os::Err err = master.transfer(device, kChipId, value, 10, nullptr, &counts);
        CHECK((value[0] == 0xA0) == (err == core_os::kOk));
        return err;
    }
};

} // namespace

RULE_CASE("S3-I2C-UNIT")
{
    start(kS3);
    I2cMaster first;
    I2cMaster second;
    CHECK(first.open(1, 4, 5) == core_os::kOk);
    CHECK(second.open(1, 6, 7) == kEspInvalidState);
    CHECK(second.open(0, 6, 7) == core_os::kOk);
    CHECK(first.close() == core_os::kOk);
    I2cMaster third;
    CHECK(third.open(1, 8, 9) == core_os::kOk);
    CHECK(bus_master::unavailablePortError() == 0x105); // ESP_ERR_NOT_FOUND: bus.i2c's own code for a port in use
}

RULE_CASE("S3-I2C-REFUSE")
{
    start(kS3);
    I2cMaster master;
    CHECK(master.open(2, 4, 5) == kEspInvalidArg);
    CHECK(master.open(0, 22, 5) == kEspInvalidArg);
    CHECK(master.open(0, 4, 22) == kEspInvalidArg);
    CHECK(bus_master::invalidPinError() == kEspInvalidArg);
    I2cMaster::Device device;
    CHECK(master.add(device, kBno055, 400'000) == kEspInvalidArg); // no unit open
    CHECK(master.open(0, 4, 5) == core_os::kOk);
    CHECK(master.add(device, kBno055, 0) == kEspInvalidArg);
    std::array<uint8_t, 1> value{};
    CHECK(master.transfer(device, {}, value, 10) == kEspInvalidArg); // not added
}

RULE_CASE("S3-I2C-FAIL")
{
    start(kS3);
    SensorBus bus(kS3);
    CHECK(bus.read() == core_os::kOk);
    CHECK(vdev::i2c::fail(0, kBno055, false, 1));
    CHECK(bus.read() == kEspInvalidState);
    CHECK(vdev::i2c::fail(0, kBno055, true, 1));
    CHECK(bus.read() == 0x107); // ESP_ERR_TIMEOUT
    CHECK(bus.counts.unit_resets == 0);
    CHECK(vdev::i2c::hold(0, true));
    CHECK(bus.read() == kEspInvalidState);
    CHECK(bus.master.lowLines() == bus_master::kSdaLow);
    CHECK(vdev::i2c::hold(0, false));
    CHECK(bus.read() == core_os::kOk);

    CHECK(bus_master::i2cFailure(kEspInvalidState) == I2cFailure::Aborted);
    CHECK(bus_master::i2cFailure(0x108) == I2cFailure::Aborted); // ESP_ERR_INVALID_RESPONSE
    CHECK(bus_master::i2cFailure(0x107) == I2cFailure::Timeout);
    CHECK(bus_master::i2cFailure(kEspInvalidArg) == I2cFailure::Driver);
    CHECK_FALSE(vdev::i2c::hold(2, true)); // a unit that the board doesn't have
}

RULE_CASE("H723-I2C-UNIT")
{
    start(kH723);
    I2cMaster first;
    I2cMaster second;
    CHECK(first.open(1, kPB9, kPB8) == core_os::kOk);
    CHECK(first.open(1, kPB9, kPB8) == kEbusy);
    CHECK(second.open(1, kPB9, kPB8) == kEbusy);
    CHECK(first.close() == core_os::kOk);
    CHECK(second.open(1, kPB9, kPB8) == core_os::kOk);
    CHECK(bus_master::unavailablePortError() == kEbusy);
}

RULE_CASE("H723-I2C-REFUSE")
{
    start(kH723);
    I2cMaster master;
    CHECK(master.open(0, kPB9, kPB8) == kEinval);
    CHECK(master.open(6, kPB9, kPB8) == kEinval);
    CHECK(master.open(2, kPB9, kPB8) == kEinval); // I2C1's (and I2C4's) pins
    CHECK(master.open(1, kPB8, kPB9) == kEinval); // the wrong way round
    CHECK(master.open(1, kPB9, kPB9) == kEinval);
    CHECK(bus_master::invalidPinError() == kEinval);
    I2cMaster::Device device;
    CHECK(master.add(device, kBno055, 400'000) == kEinval);
    CHECK(master.open(1, kPB9, kPB8) == core_os::kOk);
    std::array<uint8_t, 1> value{};
    CHECK(master.transfer(device, {}, value, 10) == kEinval);
    CHECK(master.add(device, kBno055, 1'000'001) == kEinval);
    CHECK(master.add(device, kBno055, 400'000) == core_os::kOk);
    CHECK(master.add(device, kBno055, 400'000) == kEinval);
}

RULE_CASE("H723-I2C-FAIL")
{
    start(kH723);
    SensorBus bus(kH723);
    CHECK(bus.read() == core_os::kOk);
    CHECK(vdev::i2c::fail(1, kBno055, false, 1));
    CHECK(bus.read() == -5);
    CHECK(bus.counts.unit_resets == 0);
    CHECK(vdev::i2c::fail(1, kBno055, true, 1));
    CHECK(bus.read() == -110);
    CHECK(bus.counts.unit_resets == 1);
    CHECK(vdev::i2c::hold(1, true));
    CHECK(bus.read() == -110);
    CHECK(bus.counts.unit_resets == 1);
    CHECK(bus.master.lowLines() == bus_master::kSdaLow);
    CHECK(vdev::i2c::hold(1, false));

    CHECK(bus_master::i2cFailure(-5) == I2cFailure::Aborted);
    CHECK(bus_master::i2cFailure(-110) == I2cFailure::Timeout);
    CHECK(bus_master::i2cFailure(kEinval) == I2cFailure::Driver);
    CHECK_FALSE(vdev::i2c::hold(0, true)); // a unit that the board doesn't have
}

RULE_CASE("H723-I2C-CLEAR")
{
    start(kH723);
    I2cMaster master;
    CHECK(master.clearLines().error == kEbusy); // never opened: no pins
    CHECK(master.open(1, kPB9, kPB8) == core_os::kOk);
    CHECK(vdev::i2c::hold(1, true));
    const auto refused = master.clearLines();
    CHECK(refused.error == kEbusy);
    CHECK(refused.low == bus_master::kSdaLow);
    CHECK(master.close() == core_os::kOk);
    CHECK(master.lowLines() == bus_master::kSdaLow);
    const auto cleared = master.clearLines();
    CHECK(cleared.error == core_os::kOk);
    CHECK(cleared.low == 0);
}
