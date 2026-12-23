#include "doctest.h"

#include <array>
#include <string_view>
#include <utility>

#include "drivelink/hwcaps/claims.hpp"
#include "drivelink/hwcaps/types.hpp"
#include "drivelink/protocol/gen/types.hpp"
#include "type_fixture_drive.hpp"

namespace defs = drivelink::protocol::defs;
namespace hw = drivelink::hwcaps;

namespace {

const defs::PinNeed *findPin(const defs::TypeDesc &t, uint16_t param_id)
{
    for (const defs::PinNeed &p : t.pin_needs) {
        if (p.param_id == param_id) {
            return &p;
        }
    }
    return nullptr;
}

// protocol::defs::PinFunction mirrors hwcaps::PinFunction value for value (multi_controller/D-96).
constexpr bool sameFunction(defs::PinFunction p, hw::PinFunction h)
{
    return static_cast<uint8_t>(p) == static_cast<uint8_t>(h);
}
static_assert(sameFunction(defs::PinFunction::None, hw::PinFunction::None));
static_assert(sameFunction(defs::PinFunction::GpioIn, hw::PinFunction::GpioIn));
static_assert(sameFunction(defs::PinFunction::GpioOut, hw::PinFunction::GpioOut));
static_assert(sameFunction(defs::PinFunction::GpioOpenDrain, hw::PinFunction::GpioOpenDrain));
static_assert(sameFunction(defs::PinFunction::MotorPwm, hw::PinFunction::MotorPwm));
static_assert(sameFunction(defs::PinFunction::ServoPwm, hw::PinFunction::ServoPwm));
static_assert(sameFunction(defs::PinFunction::EncoderA, hw::PinFunction::EncoderA));
static_assert(sameFunction(defs::PinFunction::EncoderB, hw::PinFunction::EncoderB));
static_assert(sameFunction(defs::PinFunction::I2cSda, hw::PinFunction::I2cSda));
static_assert(sameFunction(defs::PinFunction::I2cScl, hw::PinFunction::I2cScl));
static_assert(sameFunction(defs::PinFunction::SpiSclk, hw::PinFunction::SpiSclk));
static_assert(sameFunction(defs::PinFunction::SpiMosi, hw::PinFunction::SpiMosi));
static_assert(sameFunction(defs::PinFunction::SpiMiso, hw::PinFunction::SpiMiso));
static_assert(sameFunction(defs::PinFunction::SpiNss, hw::PinFunction::SpiNss));
static_assert(sameFunction(defs::PinFunction::SpiCs, hw::PinFunction::SpiCs));
static_assert(sameFunction(defs::PinFunction::UartTx, hw::PinFunction::UartTx));
static_assert(sameFunction(defs::PinFunction::UartRx, hw::PinFunction::UartRx));
static_assert(defs::kNoUnit == hw::kNoUnit);
static_assert(defs::kNoGpio == hw::kNoPin);
static_assert(defs::kNoParam == hw::kNoParamId);

} // namespace

TEST_CASE("pin needs: generated into the type descriptors")
{
    namespace pwm = defs::actuator_pwm_dir;
    const defs::PinNeed *pwm_pin = findPin(pwm::kDesc, pwm::kPwmPin);
    REQUIRE(pwm_pin != nullptr);
    CHECK(pwm_pin->function == defs::PinFunction::MotorPwm);
    CHECK(pwm_pin->unit_param_id == pwm::kUnit);
    CHECK(pwm_pin->sub_unit_param_id == defs::kNoParam);
    CHECK(findPin(pwm::kDesc, pwm::kDirPin)->function == defs::PinFunction::GpioOut);
    CHECK(findPin(pwm::kDesc, pwm::kDirPin)->unit_param_id == defs::kNoParam);
    CHECK(pwm::kDesc.frequency_param_id == pwm::kPwmFreqHz);

    namespace servo = defs::actuator_servo_pwm;
    const defs::PinNeed *servo_pin = findPin(servo::kDesc, servo::kPwmPin);
    REQUIRE(servo_pin != nullptr);
    CHECK(servo_pin->function == defs::PinFunction::ServoPwm);
    CHECK(servo_pin->unit_param_id == servo::kUnit);
    CHECK(servo_pin->sub_unit_param_id == servo::kLedcTimer);
    CHECK(servo::kDesc.frequency_param_id == servo::kPwmFreqHz);

    namespace quad = defs::feedback_quadrature;
    const defs::PinNeed *a = findPin(quad::kDesc, quad::kPinA);
    const defs::PinNeed *b = findPin(quad::kDesc, quad::kPinB);
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    CHECK(a->function == defs::PinFunction::EncoderA);
    CHECK(b->function == defs::PinFunction::EncoderB);
    CHECK(a->group != 0U);
    CHECK(a->group == b->group);
    CHECK(a->unit_param_id == quad::kUnit);
    CHECK(b->unit_param_id == quad::kUnit);
    CHECK(quad::kDesc.frequency_param_id == defs::kNoParam);

    namespace imu = defs::imu_i2c;
    CHECK(imu::kDesc.pin_needs.empty());

    namespace i2c = defs::bus_i2c;
    CHECK(findPin(i2c::kDesc, i2c::kSda)->function == defs::PinFunction::I2cSda);
    CHECK(findPin(i2c::kDesc, i2c::kScl)->unit_param_id == i2c::kUnit);
    CHECK(findPin(i2c::kDesc, i2c::kSda)->unit_param_id == i2c::kUnit);
    CHECK(findPin(i2c::kDesc, i2c::kBoot0)->unit_param_id == defs::kNoParam);

    namespace spi = defs::bus_spi;
    CHECK(spi::kDesc.pin_needs.size() == 8U);
    const defs::PinNeed *sclk = findPin(spi::kDesc, spi::kSclk);
    REQUIRE(sclk != nullptr);
    CHECK(sclk->unit_param_id == spi::kUnit);
    for (uint16_t cs : {spi::kCs0, spi::kCs1, spi::kCs2, spi::kCs3}) {
        const defs::PinNeed *cs_need = findPin(spi::kDesc, cs);
        REQUIRE(cs_need != nullptr);
        CHECK(cs_need->function == defs::PinFunction::SpiCs);
        CHECK(cs_need->group == sclk->group);
        CHECK(cs_need->unit_param_id == spi::kUnit);
    }

    CHECK(findPin(defs::link_aux::kDesc, defs::link_aux::kNrst)->function == defs::PinFunction::GpioOpenDrain);
}

TEST_CASE("pin needs: a pin with the drive key names its setting")
{
    namespace fx = defs::fixture_drive;
    constexpr std::array<std::pair<uint16_t, uint16_t>, 4> kSettings{{
        {fx::kPwmPin, fx::kPwmPinDrive},
        {fx::kReset, fx::kResetDrive},
        {fx::kSense, defs::kNoParam},
        {fx::kLed, defs::kNoParam},
    }};
    for (const auto &[pin, setting] : kSettings) {
        CAPTURE(pin);
        CHECK(findPin(fx::kDesc, pin)->drive_param_id == setting);
    }

    for (uint16_t id : {fx::kPwmPinDrive, fx::kResetDrive}) {
        const defs::ItemDesc *drive = defs::findItem(fx::kDesc, id);
        REQUIRE(drive != nullptr);
        CHECK(drive->type == defs::ValueType::Enum);
        // The names and numbers of hwcaps::DriveLevel (pin_drive/D-1). Every drive setting comes
        // from the one list in tools/genlib/drive_levels.py, so the fixture's stand for all.
        constexpr std::array<std::pair<std::string_view, hw::DriveLevel>, 5> kLevels{{
            {"auto", hw::DriveLevel::Auto},
            {"low", hw::DriveLevel::Low},
            {"medium", hw::DriveLevel::Medium},
            {"high", hw::DriveLevel::High},
            {"very_high", hw::DriveLevel::VeryHigh},
        }};
        REQUIRE(drive->enum_values.size() == kLevels.size());
        for (size_t i = 0; i < kLevels.size(); ++i) {
            CHECK(std::string_view{drive->enum_values[i].name} == kLevels[i].first);
            CHECK(drive->enum_values[i].value == static_cast<uint8_t>(kLevels[i].second));
        }
        CHECK(drive->default_bits == static_cast<uint32_t>(hw::DriveLevel::Auto));
        CHECK(drive->flags == defs::flagBits(defs::ItemFlag::Persist, defs::ItemFlag::LockedWhileArmed));
    }
}

TEST_CASE("pin needs: match the descriptors' gpio and unit flags")
{
    for (const defs::TypeDesc *t : defs::kTypeTable) {
        CAPTURE(t->type_id);
        size_t gpio_params = 0;
        for (const defs::ItemDesc &item : t->items) {
            CAPTURE(item.id);
            if (defs::hasFlag(item, defs::ItemFlag::Gpio)) {
                ++gpio_params;
                const defs::PinNeed *need = findPin(*t, item.id);
                REQUIRE(need != nullptr);
                CHECK(need->function != defs::PinFunction::None);
            }
            if (defs::hasFlag(item, defs::ItemFlag::HwUnit)) {
                CHECK(item.type == defs::ValueType::U8);
                CHECK(item.default_bits == defs::kNoUnit);
                CHECK(defs::hasFlag(item, defs::ItemFlag::RebootRequired));
                bool serves = false;
                for (const defs::PinNeed &p : t->pin_needs) {
                    serves = serves || p.unit_param_id == item.id || p.sub_unit_param_id == item.id;
                }
                CHECK(serves);
            }
        }
        if (t->remote_pin_needs) {
            CHECK(gpio_params == 0U);
            CHECK_FALSE(t->pin_needs.empty());
        } else {
            CHECK(t->pin_needs.size() == gpio_params);
        }
        CHECK(t->pin_needs.size() <= hw::kMaxPinsPerInstance); // one checker instance holds them
        for (const defs::PinNeed &p : t->pin_needs) {
            CAPTURE(p.param_id);
            const auto *pin = defs::findItem(*t, p.param_id);
            REQUIRE(pin != nullptr);
            CHECK(defs::hasFlag(*pin, defs::ItemFlag::Gpio) == !t->remote_pin_needs);
            if (p.unit_param_id != defs::kNoParam) {
                const defs::ItemDesc *unit = defs::findItem(*t, p.unit_param_id);
                REQUIRE(unit != nullptr);
                CHECK(defs::hasFlag(*unit, defs::ItemFlag::HwUnit));
            }
            if (p.sub_unit_param_id != defs::kNoParam) {
                const defs::ItemDesc *sub = defs::findItem(*t, p.sub_unit_param_id);
                REQUIRE(sub != nullptr);
                CHECK(defs::hasFlag(*sub, defs::ItemFlag::HwUnit));
            }
        }
    }
}

TEST_CASE("pin needs: claimsFor reads a descriptor's needs")
{
    namespace servo = defs::actuator_servo_pwm;
    const auto value = [](uint16_t id) -> uint32_t {
        switch (id) {
            case servo::kPwmPin: return 4U;
            case servo::kUnit: return 1U;
            default: return defs::findItem(servo::kDesc, id)->default_bits;
        }
    };
    std::array<hw::PinClaimRequest, hw::kMaxPinsPerInstance> claims{};
    REQUIRE(hw::claimsFor(servo::kDesc.pin_needs, servo::kDesc.frequency_param_id, value, claims) == 1U);
    CHECK(claims[0].pin == 4U);
    CHECK(claims[0].fn == hw::PinFunction::ServoPwm);
    CHECK(claims[0].unit == 1U);
    CHECK(claims[0].sub_unit == hw::kNoUnit); // ledc_timer left at its default
    CHECK(claims[0].frequency_hz == defs::findItem(servo::kDesc, servo::kPwmFreqHz)->default_bits);
}
