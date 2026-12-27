#include "doctest.h"

#include <array>
#include <initializer_list>
#include <span>

#include "core_os/realtime.hpp"
#include "drivelink/hwcaps/checker.hpp"
#include "drivelink/hwcaps/claims.hpp"
#include "drivelink/hwcaps/registry.hpp"

using namespace drivelink::hwcaps;

namespace {

/// checkLayout() with a checker of its own.
size_t checkLayout(const Board &board, std::span<const InstanceRequest> instances, std::span<CheckResult> out)
{
    LayoutChecker checker;
    return checkLayout(checker, board, instances, out);
}

constexpr std::array<PinOverlay, 17> kTestS3Overlays{{
    {19U, pin_flag::kReserved, "USB_D-"},
    {20U, pin_flag::kReserved, "USB_D+"},
    {26U, pin_flag::kReserved, "FLASH"},
    {27U, pin_flag::kReserved, "FLASH"},
    {28U, pin_flag::kReserved, "FLASH"},
    {29U, pin_flag::kReserved, "FLASH"},
    {30U, pin_flag::kReserved, "FLASH"},
    {31U, pin_flag::kReserved, "FLASH"},
    {32U, pin_flag::kReserved, "FLASH"},
    {33U, pin_flag::kReserved, "PSRAM"},
    {34U, pin_flag::kReserved, "PSRAM"},
    {35U, pin_flag::kReserved, "PSRAM"},
    {36U, pin_flag::kReserved, "PSRAM"},
    {37U, pin_flag::kReserved, "PSRAM"},
    {43U, pin_flag::kLinkOnly, "UART0_TX"},
    {44U, pin_flag::kLinkOnly, "UART0_RX"},
    {0U, pin_flag::kStrap | pin_flag::kUnsafeAtReset, "BOOT"},
}};

const Board kTestS3Board{
    BoardId::Esp32s3Devkit,
    "test_s3",
    &kMcuEsp32s3,
    LinkTransport::Uart,
    43U,
    44U,
    48U,
    1U,
    kTestS3Overlays,
};

constexpr std::array<PinOverlay, 6> kTestH7Overlays{{
    {stm32Pin('A', 11), pin_flag::kReserved, "USB_DM"},
    {stm32Pin('A', 12), pin_flag::kReserved, "USB_DP"},
    {stm32Pin('A', 13), pin_flag::kReserved, "SWDIO"},
    {stm32Pin('A', 14), pin_flag::kReserved, "SWCLK"},
    {stm32Pin('A', 15), pin_flag::kUnsafeAtReset, "JTDI"},
    {stm32Pin('C', 0), pin_flag::kInputOnly, "IN_ONLY_TEST"},
}};

const Board kTestH7Board{
    BoardId::WeactMiniStm32h723,
    "test_h7",
    &kMcuStm32h723vgtx,
    LinkTransport::UsbCdc,
    kNoPin,
    kNoPin,
    stm32Pin('E', 3),
    2U,
    kTestH7Overlays,
};

} // namespace

TEST_CASE("hwcaps checker: WeAct reserves TIM5 without excluding another AF on PA0")
{
    std::array claims{PinClaimRequest{stm32Pin('A', 0), PinFunction::ServoPwm, kNoGroup,
                                      PeripheralKind::Timer, 5U}};
    CHECK(checkInstance(kBoardWeactMiniStm32h723, {0U, claims}).conflict == ConflictKind::InvalidUnit);
    claims[0].unit = 2;
    CHECK(checkInstance(kBoardWeactMiniStm32h723, {0U, claims}).ok());
}

TEST_CASE("hwcaps checker: automatic and grouped allocation respects reserved units")
{
    std::array timer_claims{
        PinClaimRequest{stm32Pin('A', 0), PinFunction::EncoderA, 1, PeripheralKind::Timer, 5},
        PinClaimRequest{stm32Pin('A', 1), PinFunction::EncoderB, 1, PeripheralKind::Timer, 5},
    };
    std::array<ResolvedPin, 2> resolved{};
    CHECK(checkInstance(kBoardWeactMiniStm32h723, {0U, timer_claims}).conflict == ConflictKind::InvalidUnit);
    timer_claims[0].unit = kNoUnit;
    timer_claims[1].unit = kNoUnit;
    REQUIRE(checkInstance(kBoardWeactMiniStm32h723, {0U, timer_claims}, {}, resolved).ok());
    CHECK(resolved[0].unit == 2);
    CHECK(resolved[1].unit == 2);

    auto pooled_board = kTestS3Board;
    const std::array reserved{ReservedUnit{PeripheralKind::Mcpwm, 0, "reserved"}};
    pooled_board.reserved_units = reserved;
    std::array claim{PinClaimRequest{1, PinFunction::MotorPwm, kNoGroup, PeripheralKind::Mcpwm, 0}};
    CHECK(checkInstance(pooled_board, {0U, claim}).conflict == ConflictKind::InvalidUnit);
    claim[0].unit = kNoUnit;
    REQUIRE(checkInstance(pooled_board, {0U, claim}, {}, resolved).ok());
    CHECK(resolved[0].unit != 0);
}

TEST_CASE("hwcaps checker: pin flags, existence, extra reserved, and link pins")
{
    CHECK_FALSE(isModulePinAllowed(kTestS3Board, 19U));
    CHECK_FALSE(isModulePinAllowed(kTestS3Board, 22U));
    CHECK_FALSE(isModulePinAllowed(kTestS3Board, 43U));
    CHECK(isModulePinAllowed(kTestS3Board, 1U));
    CHECK(isLinkPinAllowed(kTestS3Board, 43U));
    CHECK_FALSE(isLinkPinAllowed(kTestS3Board, 19U));

    CHECK(isValidUartLink(kTestS3Board, 43U, 44U));
    CHECK_FALSE(isValidUartLink(kTestS3Board, 43U, 43U));
    CHECK_FALSE(isValidUartLink(kTestS3Board, 19U, 44U));
    CHECK_FALSE(isValidUartLink(kTestS3Board, 22U, 44U));

    // Missing pin -> NoSuchPin.
    const std::array c_missing{PinClaimRequest{22U, PinFunction::GpioOut}};
    CHECK(checkInstance(kTestS3Board, {0U, c_missing}).conflict == ConflictKind::NoSuchPin);

    // Reserved & LinkOnly -> PinReserved.
    const std::array c_reserved{PinClaimRequest{26U, PinFunction::GpioOut}};
    CHECK(checkInstance(kTestS3Board, {0U, c_reserved}).conflict == ConflictKind::PinReserved);
    const std::array c_link{PinClaimRequest{43U, PinFunction::GpioOut}};
    CHECK(checkInstance(kTestS3Board, {0U, c_link}).conflict == ConflictKind::PinReserved);

    // Extra reserved pins (active UART link pins).
    CheckOptions opts;
    opts.extra_reserved_pins.insert(17U);
    opts.extra_reserved_pins.insert(18U);
    const std::array c_extra{PinClaimRequest{17U, PinFunction::GpioOut}};
    CHECK(checkInstance(kTestS3Board, {0U, c_extra}, opts).conflict == ConflictKind::PinReserved);

    // UnsafeAtReset blocks outputs, allows inputs.
    const std::array c_unsafe_out{PinClaimRequest{0U, PinFunction::GpioOut}};
    CHECK(checkInstance(kTestS3Board, {0U, c_unsafe_out}).conflict == ConflictKind::UnsafeAtReset);
    const std::array c_unsafe_in{PinClaimRequest{0U, PinFunction::EncoderA, 1U, PeripheralKind::Pcnt, 0U}};
    CHECK(checkInstance(kTestS3Board, {0U, c_unsafe_in}).ok());

    // InputOnly blocks outputs, allows inputs.
    const std::array c_in_only_out{PinClaimRequest{stm32Pin('C', 0), PinFunction::GpioOut}};
    CHECK(checkInstance(kTestH7Board, {0U, c_in_only_out}).conflict == ConflictKind::InputOnly);
    const std::array c_in_only_in{PinClaimRequest{stm32Pin('C', 0), PinFunction::GpioIn}};
    CHECK(checkInstance(kTestH7Board, {0U, c_in_only_in}).ok());

    // kNoPin claims are skipped.
    const std::array c_optional{PinClaimRequest{kNoPin, PinFunction::GpioOut}, PinClaimRequest{1U, PinFunction::GpioOut}};
    CHECK(checkInstance(kTestS3Board, {0U, c_optional}).ok());

    // Intra-instance duplicate pin -> PinConflict.
    const std::array c_dup{PinClaimRequest{1U, PinFunction::MotorPwm}, PinClaimRequest{1U, PinFunction::GpioOut}};
    CHECK(checkInstance(kTestS3Board, {0U, c_dup}).conflict == ConflictKind::PinConflict);
}

TEST_CASE("hwcaps checker: closed pin groups refuse their pins like reserved ones")
{
    const Board &b = kBoardEsp32s3Devkit;
    const std::array out{PinClaimRequest{33U, PinFunction::GpioOut}};
    const std::array cs{PinClaimRequest{26U, PinFunction::GpioIn}};

    // Every group closed: the default, for callers that don't know the device.
    CHECK(checkInstance(b, {0U, out}).conflict == ConflictKind::PinReserved);
    CHECK(checkInstance(b, {0U, cs}).conflict == ConflictKind::PinReserved);

    CheckOptions opts;
    opts.closed_groups = pin_group::kPsram; // quad PSRAM: octal open
    for (uint8_t pin : std::initializer_list<uint8_t>{33U, 34U, 35U, 36U, 37U}) {
        CAPTURE(pin);
        CHECK(pinGroup(b, pin) == pin_group::kOctal);
        CHECK((pinFlags(b, pin, opts.closed_groups) & pin_flag::kUnsafeAtReset) == 0U);
        const std::array claim{PinClaimRequest{pin, PinFunction::GpioOut}};
        CHECK(checkInstance(b, {0U, claim}, opts).ok());
    }
    CHECK(checkInstance(b, {0U, cs}, opts).conflict == ConflictKind::PinReserved);
    opts.closed_groups = pin_group::kNone; // no PSRAM: both open
    CHECK(checkInstance(b, {0U, cs}, opts).ok());
    opts.closed_groups = pin_group::kOctal;
    CHECK(checkInstance(b, {0U, out}, opts).conflict == ConflictKind::PinReserved);

    // Flash pins stay reserved with every group open.
    const std::array flash{PinClaimRequest{30U, PinFunction::GpioIn}};
    opts.closed_groups = pin_group::kNone;
    CHECK(checkInstance(b, {0U, flash}, opts).conflict == ConflictKind::PinReserved);

    // A LayoutChecker keeps the groups from reset() and still sees conflicts on them.
    LayoutChecker checker;
    checker.reset(b, opts);
    REQUIRE(checker.check({0U, out}).ok());
    checker.commit();
    CHECK(checker.check({1U, out}).conflict == ConflictKind::PinConflict);
    opts.closed_groups = pin_group::kAll;
    checker.reset(b, opts);
    CHECK(checker.check({0U, out}).conflict == ConflictKind::PinReserved);
}

TEST_CASE("hwcaps checker: ESP32-S3 pooled limits, explicit units, and LEDC freq timers")
{
    // 6 MCPWM motors fit; 7th hits PoolExhausted when unit is auto.
    std::array<std::array<PinClaimRequest, 2>, 7> motor_claims{};
    std::array<InstanceRequest, 7> motor_insts{};
    for (uint8_t i = 0; i < 7U; ++i) {
        const uint8_t p1 = static_cast<uint8_t>(1U + 2U * i);
        const uint8_t p2 = static_cast<uint8_t>(2U + 2U * i);
        motor_claims[i] = {{{p1, PinFunction::MotorPwm, 0U, PeripheralKind::Mcpwm, kNoUnit, kNoUnit, 25000U},
                            {p2, PinFunction::GpioOut}}};
        motor_insts[i] = InstanceRequest{i, motor_claims[i]};
    }
    std::array<CheckResult, 7> out{};
    CHECK(checkLayout(kTestS3Board, motor_insts, out) == 1U);
    for (size_t i = 0; i < 6U; ++i) {
        CHECK(out[i].ok());
    }
    CHECK(out[6].conflict == ConflictKind::PoolExhausted);

    // Explicit unit out of range -> InvalidUnit; explicit unit collision -> UnitBusy.
    const std::array bad_unit{PinClaimRequest{1U, PinFunction::MotorPwm, 0U, PeripheralKind::Mcpwm, 6U}};
    CHECK(checkInstance(kTestS3Board, {0U, bad_unit}).conflict == ConflictKind::InvalidUnit);

    const std::array m0{PinClaimRequest{1U, PinFunction::MotorPwm, 0U, PeripheralKind::Mcpwm, 2U}};
    const std::array m1{PinClaimRequest{2U, PinFunction::MotorPwm, 0U, PeripheralKind::Mcpwm, 2U}};
    const std::array two_motors{InstanceRequest{0U, m0}, InstanceRequest{1U, m1}};
    std::array<CheckResult, 2> out2{};
    CHECK(checkLayout(kTestS3Board, two_motors, out2) == 1U);
    CHECK(out2[0].ok());
    CHECK(out2[1].conflict == ConflictKind::UnitBusy);
    CHECK(out2[1].conflict_with_instance == 0U);

    // LEDC: two servos on timer 0 at 50 Hz ok; 3rd on timer 0 at 100 Hz -> FrequencyConflict (multi_controller/D-70).
    const std::array s0{PinClaimRequest{1U, PinFunction::ServoPwm, 0U, PeripheralKind::Ledc, 0U, 0U, 50U}};
    const std::array s1{PinClaimRequest{2U, PinFunction::ServoPwm, 0U, PeripheralKind::Ledc, 1U, 0U, 50U}};
    const std::array s2{PinClaimRequest{3U, PinFunction::ServoPwm, 0U, PeripheralKind::Ledc, 2U, 0U, 100U}};
    const std::array s3{PinClaimRequest{4U, PinFunction::ServoPwm, 0U, PeripheralKind::Ledc, 2U, 1U, 100U}};
    const std::array servos{InstanceRequest{0U, s0}, InstanceRequest{1U, s1}, InstanceRequest{2U, s2},
                            InstanceRequest{3U, s3}};
    std::array<CheckResult, 4> sout{};
    CHECK(checkLayout(kTestS3Board, servos, sout) == 1U);
    CHECK(sout[0].ok());
    CHECK(sout[1].ok());
    CHECK(sout[2].conflict == ConflictKind::FrequencyConflict);
    CHECK(sout[2].conflict_with_instance == 0U);
    // Failed s2 must not reserve pin 3 or unit 2, so s3 (timer 1 at 100 Hz) succeeds.
    CHECK(sout[3].ok());
}

TEST_CASE("hwcaps checker: STM32 fixed-AF shared timers, encoders, buses, and conflict kinds")
{
    // PA8 = TIM1_CH1, PA9 = TIM1_CH2, PA10 = TIM1_CH3.
    const std::array pwm_a8{PinClaimRequest{stm32Pin('A', 8), PinFunction::MotorPwm, 0U, PeripheralKind::Timer, 1U,
                                            kNoUnit, 25000U},
                            PinClaimRequest{stm32Pin('B', 0), PinFunction::GpioOut}};
    const std::array pwm_a9_same{PinClaimRequest{stm32Pin('A', 9), PinFunction::MotorPwm, 0U, PeripheralKind::Timer, 1U,
                                                 kNoUnit, 25000U}};
    const std::array pwm_a10_diff_freq{PinClaimRequest{stm32Pin('A', 10), PinFunction::ServoPwm, 0U,
                                                       PeripheralKind::Timer, 1U, kNoUnit, 50U}};

    // TooManyClaims when an instance exceeds kMaxPinsPerInstance.
    {
        std::array<PinClaimRequest, kMaxPinsPerInstance + 1U> too_many{};
        CHECK(checkInstance(kTestH7Board, {0U, too_many}).conflict == ConflictKind::TooManyClaims);
    }

    // Shared timer at same frequency succeeds (multi_controller/D-67), different frequency fails FrequencyConflict.
    {
        const std::array insts{InstanceRequest{0U, pwm_a8}, InstanceRequest{1U, pwm_a9_same},
                               InstanceRequest{2U, pwm_a10_diff_freq}};
        std::array<CheckResult, 3> out{};
        CHECK(checkLayout(kTestH7Board, insts, out) == 1U);
        CHECK(out[0].ok());
        CHECK(out[1].ok());
        CHECK(out[2].conflict == ConflictKind::FrequencyConflict);
        CHECK(out[2].conflict_with_instance == 0U);
    }

    // Two channels on same timer with explicit channel collision via resolved vs another pin on CH1 (PE9 = TIM1_CH1).
    {
        const std::array pe9_ch1{PinClaimRequest{stm32Pin('E', 9), PinFunction::MotorPwm, 0U, PeripheralKind::Timer, 1U,
                                                 kNoUnit, 25000U}};
        const std::array insts{InstanceRequest{0U, pwm_a8}, InstanceRequest{1U, pe9_ch1}};
        std::array<CheckResult, 2> out{};
        CHECK(checkLayout(kTestH7Board, insts, out) == 1U);
        CHECK(out[0].ok());
        CHECK(out[1].conflict == ConflictKind::ChannelConflict);
        CHECK(out[1].conflict_with_instance == 0U);
    }

    // Encoder group: PA6 (TIM3_CH1) + PA7 (TIM3_CH2) ok, and TIM3 becomes UnitBusy for PWM on PB0 (TIM3_CH3).
    {
        const std::array enc3{PinClaimRequest{stm32Pin('A', 6), PinFunction::EncoderA, 1U, PeripheralKind::Timer, 3U},
                              PinClaimRequest{stm32Pin('A', 7), PinFunction::EncoderB, 1U, PeripheralKind::Timer, 3U}};
        const std::array pwm_b0_tim3{PinClaimRequest{stm32Pin('B', 0), PinFunction::MotorPwm, 0U, PeripheralKind::Timer,
                                                     3U, kNoUnit, 20000U}};
        const std::array insts{InstanceRequest{0U, enc3}, InstanceRequest{1U, pwm_b0_tim3}};
        std::array<CheckResult, 2> out{};
        CHECK(checkLayout(kTestH7Board, insts, out) == 1U);
        CHECK(out[0].ok());
        CHECK(out[1].conflict == ConflictKind::UnitBusy);
        CHECK(out[1].conflict_with_instance == 0U);
    }

    // Encoder pins on different timers with group=1 -> GroupMismatch.
    {
        const std::array bad_enc{PinClaimRequest{stm32Pin('A', 8), PinFunction::EncoderA, 1U},
                                 PinClaimRequest{stm32Pin('B', 3), PinFunction::EncoderB, 1U}};
        CHECK(checkInstance(kTestH7Board, {0U, bad_enc}).conflict == ConflictKind::GroupMismatch);
    }

    // PinFunction vs UnitPinMismatch: PA10 supports MotorPwm on TIM1, not TIM2; PA12 has no MotorPwm at all.
    {
        const std::array wrong_unit{PinClaimRequest{stm32Pin('A', 10), PinFunction::MotorPwm, 0U, PeripheralKind::Timer,
                                                    2U}};
        CHECK(checkInstance(kTestH7Board, {0U, wrong_unit}).conflict == ConflictKind::UnitPinMismatch);

        const std::array no_pwm{PinClaimRequest{stm32Pin('C', 13), PinFunction::MotorPwm}};
        CHECK(checkInstance(kTestH7Board, {0U, no_pwm}).conflict == ConflictKind::PinFunction);
    }

    // I2C1 group coherence + ResolvedPin AF output: PB8 (SCL) + PB9 (SDA) resolve to I2C1 AF4.
    {
        const std::array i2c1{PinClaimRequest{stm32Pin('B', 9), PinFunction::I2cSda, 1U, PeripheralKind::I2c, 1U},
                              PinClaimRequest{stm32Pin('B', 8), PinFunction::I2cScl, 1U, PeripheralKind::I2c, 1U}};
        std::array<ResolvedPin, 2> resolved{};
        const CheckResult r = checkInstance(kTestH7Board, {0U, i2c1}, {}, resolved);
        REQUIRE(r.ok());
        CHECK(resolved[0].peripheral == PeripheralKind::I2c);
        CHECK(resolved[0].unit == 1U);
        CHECK(resolved[0].alt_func == 4U);
        CHECK(resolved[1].unit == 1U);
        CHECK(resolved[1].alt_func == 4U);
    }

    // SPI1 group (PB3 SCLK, PB4 MISO, PD7 MOSI) + GPIO CS.
    {
        const std::array spi1{PinClaimRequest{stm32Pin('B', 3), PinFunction::SpiSclk, 1U, PeripheralKind::Spi, 1U},
                              PinClaimRequest{stm32Pin('B', 4), PinFunction::SpiMiso, 1U, PeripheralKind::Spi, 1U},
                              PinClaimRequest{stm32Pin('D', 7), PinFunction::SpiMosi, 1U, PeripheralKind::Spi, 1U},
                              PinClaimRequest{stm32Pin('D', 6), PinFunction::GpioOut}};
        std::array<ResolvedPin, 4> resolved{};
        const CheckResult r = checkInstance(kTestH7Board, {0U, spi1}, {}, resolved);
        REQUIRE(r.ok());
        CHECK(resolved[0].alt_func == 5U);
        CHECK(resolved[3].peripheral == PeripheralKind::Gpio);
    }

    // STM32 SPI master with software-driven SpiCs pins in the SPI group: arbitrary output GPIOs work.
    {
        CheckOptions strict;
        strict.require_explicit_units = true;
        const std::array spi1_cs{PinClaimRequest{stm32Pin('B', 3), PinFunction::SpiSclk, 1U, PeripheralKind::None, 1U},
                                 PinClaimRequest{stm32Pin('B', 4), PinFunction::SpiMiso, 1U, PeripheralKind::None, 1U},
                                 PinClaimRequest{stm32Pin('D', 7), PinFunction::SpiMosi, 1U, PeripheralKind::None, 1U},
                                 PinClaimRequest{stm32Pin('D', 6), PinFunction::SpiCs, 1U, PeripheralKind::None, 1U},
                                 PinClaimRequest{stm32Pin('D', 5), PinFunction::SpiCs, 1U, PeripheralKind::None, 1U},
                                 PinClaimRequest{stm32Pin('D', 4), PinFunction::SpiCs, 1U, PeripheralKind::None, 1U},
                                 PinClaimRequest{stm32Pin('D', 3), PinFunction::SpiCs, 1U, PeripheralKind::None, 1U}};
        std::array<ResolvedPin, 7> resolved{};
        const CheckResult r = checkInstance(kTestH7Board, {0U, spi1_cs}, strict, resolved);
        REQUIRE(r.ok());
        CHECK(resolved[3].peripheral == PeripheralKind::Spi);
        CHECK(resolved[3].unit == 1U);
        CHECK(resolved[3].alt_func == kNoAltFunc);

        const std::array unsafe_cs{PinClaimRequest{stm32Pin('B', 3), PinFunction::SpiSclk, 1U, PeripheralKind::None, 1U},
                                   PinClaimRequest{stm32Pin('A', 15), PinFunction::SpiCs, 1U, PeripheralKind::None, 1U}};
        CHECK(checkInstance(kTestH7Board, {0U, unsafe_cs}, strict).conflict == ConflictKind::UnsafeAtReset);
    }
}

TEST_CASE("hwcaps checker: ESP32-S3 SPI per-unit chip-select capacity (SPI2=6, SPI3=3)")
{
    CheckOptions strict;
    strict.require_explicit_units = true;

    const auto makeSpi = [](uint8_t unit, size_t cs_count) {
        std::array<PinClaimRequest, kMaxPinsPerInstance> claims{};
        claims[0] = {1U, PinFunction::SpiSclk, 1U, PeripheralKind::None, unit};
        claims[1] = {2U, PinFunction::SpiMosi, 1U, PeripheralKind::None, unit};
        claims[2] = {4U, PinFunction::SpiMiso, 1U, PeripheralKind::None, unit};
        for (size_t i = 0; i < cs_count; ++i) {
            claims[3U + i] = {static_cast<uint8_t>(5U + i), PinFunction::SpiCs, 1U, PeripheralKind::None, unit};
        }
        return std::pair{claims, 3U + cs_count};
    };

    // SPI2 supports up to 6 CS lines; 7th fails CsLimit.
    {
        const auto [ok_claims, ok_n] = makeSpi(2U, 6U);
        CHECK(checkInstance(kTestS3Board, {0U, std::span(ok_claims.data(), ok_n)}, strict).ok());
        const auto [bad_claims, bad_n] = makeSpi(2U, 7U);
        const CheckResult r = checkInstance(kTestS3Board, {0U, std::span(bad_claims.data(), bad_n)}, strict);
        CHECK(r.conflict == ConflictKind::CsLimit);
        CHECK(r.claim_index == 9U);
        CHECK(r.peripheral == PeripheralKind::Spi);
        CHECK(r.unit == 2U);
    }

    // SPI3 supports 3 CS lines; 4th fails CsLimit.
    {
        const auto [ok_claims, ok_n] = makeSpi(3U, 3U);
        CHECK(checkInstance(kTestS3Board, {0U, std::span(ok_claims.data(), ok_n)}, strict).ok());
        const auto [bad_claims, bad_n] = makeSpi(3U, 4U);
        const CheckResult r = checkInstance(kTestS3Board, {0U, std::span(bad_claims.data(), bad_n)}, strict);
        CHECK(r.conflict == ConflictKind::CsLimit);
        CHECK(r.claim_index == 6U);
        CHECK(r.peripheral == PeripheralKind::Spi);
        CHECK(r.unit == 3U);
    }
}

namespace {

// A GPIO-matrix MCU with more I2C units than the layout can hold, so the
// kMaxUnitClaims limit is reachable.
constexpr size_t kWidePins = 140;

constexpr std::array<PinDesc, kWidePins> makeWidePins()
{
    std::array<PinDesc, kWidePins> pins{};
    for (size_t i = 0; i < kWidePins; ++i) {
        pins[i].code = static_cast<uint8_t>(i);
        pins[i].name = "P";
    }
    return pins;
}

constexpr std::array<PinDesc, kWidePins> kWidePinTable = makeWidePins();
constexpr std::array<PeripheralPool, 2> kWidePools{{{PeripheralKind::I2c, 0U, 100U, 0U, 0U, true},
                                                     {PeripheralKind::Ledc, 0U, 100U, 0U, 40U, true}}};

const Mcu kWideMcu{McuKind::Unknown, "wide", 1U, 0U, 0U, true, 0U, kWidePinTable, kWidePools};
const Board kWideBoard{BoardId::Unknown, "wide", &kWideMcu, LinkTransport::None, kNoPin, kNoPin, kNoPin, 0U, {}};

/// An I2C bus on pins `(2 * unit, 2 * unit + 1)` and the given unit.
constexpr std::array<PinClaimRequest, 2> i2cBus(uint8_t unit, uint8_t group = 1U)
{
    return {{{static_cast<uint8_t>(2U * unit), PinFunction::I2cSda, group, PeripheralKind::I2c, unit},
             {static_cast<uint8_t>(2U * unit + 1U), PinFunction::I2cScl, group, PeripheralKind::I2c, unit}}};
}

} // namespace

TEST_CASE("hwcaps checker: the unit limit counts every new unit of the instance")
{
    constexpr size_t kFull = kMaxUnitClaims - 1U;
    std::array<std::array<PinClaimRequest, 2>, kFull> buses{};
    std::array<InstanceRequest, kFull + 1U> insts{};
    for (size_t i = 0; i < kFull; ++i) {
        buses[i] = i2cBus(static_cast<uint8_t>(i));
        insts[i] = InstanceRequest{static_cast<uint8_t>(i), buses[i]};
    }
    std::array<CheckResult, kFull + 1U> out{};

    SUBCASE("one more unit fills the layout")
    {
        const auto last = i2cBus(static_cast<uint8_t>(kFull));
        insts[kFull] = InstanceRequest{static_cast<uint8_t>(kFull), last};
        CHECK(checkLayout(kWideBoard, insts, out) == 0U);
    }
    SUBCASE("two new units at 63 are refused, not written past the table")
    {
        const auto a = i2cBus(static_cast<uint8_t>(kFull), 1U);
        const auto b = i2cBus(static_cast<uint8_t>(kFull + 1U), 2U);
        const std::array two{a[0], a[1], b[0], b[1]};
        insts[kFull] = InstanceRequest{static_cast<uint8_t>(kFull), two};
        CHECK(checkLayout(kWideBoard, insts, out) == 1U);
        CHECK(out[kFull].conflict == ConflictKind::TooManyClaims);
        CHECK(out[kFull].claim_index == 2U);
    }
}

TEST_CASE("hwcaps checker: a full frequency table is refused, not dropped")
{
    std::array<std::array<PinClaimRequest, 1>, kMaxFreqClaims + 1U> servos{};
    std::array<InstanceRequest, kMaxFreqClaims + 1U> insts{};
    for (uint8_t i = 0; i <= kMaxFreqClaims; ++i) {
        servos[i] = {{{i, PinFunction::ServoPwm, 0U, PeripheralKind::None, i, i, 50U}}};
        insts[i] = InstanceRequest{i, servos[i]};
    }
    std::array<CheckResult, kMaxFreqClaims + 1U> out{};
    CHECK(checkLayout(kWideBoard, insts, out) == 1U);
    CHECK(out[kMaxFreqClaims - 1U].ok());
    CHECK(out[kMaxFreqClaims].conflict == ConflictKind::TooManyClaims);
    CHECK(out[kMaxFreqClaims].unit == kMaxFreqClaims);

    // A timer already in the table still takes another channel.
    servos[kMaxFreqClaims][0].sub_unit = 0U;
    CHECK(checkLayout(kWideBoard, insts, out) == 0U);

    // Two channels on the last new timer count it once; a third on one more timer is refused there.
    constexpr uint8_t kLast = kMaxFreqClaims - 1U;
    const PinClaimRequest on_last{40U, PinFunction::ServoPwm, 0U, PeripheralKind::None, 40U, kLast, 50U};
    std::array<PinClaimRequest, 3> last{on_last, on_last, on_last};
    last[1].pin = last[1].unit = 41U;
    last[2].pin = last[2].unit = 42U;
    last[2].sub_unit = kLast + 1U;
    insts[kLast] = InstanceRequest{kLast, std::span(last).first(2)};
    CHECK(checkLayout(kWideBoard, insts, out) == 0U);
    insts[kLast] = InstanceRequest{kLast, last};
    CHECK(checkLayout(kWideBoard, insts, out) == 1U);
    CHECK(out[kLast].unit == kLast + 1U);
    CHECK(out[kLast].conflict == ConflictKind::TooManyClaims);
    CHECK(out[kLast].claim_index == 2U);
}

TEST_CASE("hwcaps checker: fixed-AF groups resolve jointly when their claims interleave")
{
    // Encoder on TIM3 (group 1: PA6, PA7) and I2C1 (group 2: PB9, PB8), claims interleaved.
    const std::array mixed{PinClaimRequest{stm32Pin('A', 6), PinFunction::EncoderA, 1U},
                           PinClaimRequest{stm32Pin('B', 9), PinFunction::I2cSda, 2U},
                           PinClaimRequest{stm32Pin('A', 7), PinFunction::EncoderB, 1U},
                           PinClaimRequest{stm32Pin('B', 8), PinFunction::I2cScl, 2U},
                           PinClaimRequest{stm32Pin('B', 0), PinFunction::GpioOut}};
    std::array<ResolvedPin, 5> resolved{};
    REQUIRE(checkInstance(kTestH7Board, {0U, mixed}, {}, resolved).ok());
    const std::array<PeripheralKind, 5> kinds{PeripheralKind::Timer, PeripheralKind::I2c, PeripheralKind::Timer,
                                              PeripheralKind::I2c, PeripheralKind::Gpio};
    const std::array<uint8_t, 4> units{3U, 1U, 3U, 1U};
    for (size_t i = 0; i < resolved.size(); ++i) {
        CHECK(resolved[i].peripheral == kinds[i]);
        CHECK((i >= units.size() || resolved[i].unit == units[i]));
    }

    // The second group can't share a timer (PA8 is TIM1, PB3 TIM2): reported at its last claim.
    const std::array bad{PinClaimRequest{stm32Pin('B', 0), PinFunction::GpioOut},
                         PinClaimRequest{stm32Pin('A', 6), PinFunction::EncoderA, 1U},
                         PinClaimRequest{stm32Pin('A', 8), PinFunction::EncoderA, 2U},
                         PinClaimRequest{stm32Pin('A', 7), PinFunction::EncoderB, 1U},
                         PinClaimRequest{stm32Pin('B', 3), PinFunction::EncoderB, 2U}};
    const CheckResult r = checkInstance(kTestH7Board, {0U, bad});
    CHECK(r.conflict == ConflictKind::GroupMismatch);
    CHECK(r.claim_index == 4U);
}

TEST_CASE("hwcaps checker: pool and overlay lookups return the first match or nothing")
{
    REQUIRE(findPool(*kTestS3Board.mcu, PeripheralKind::Pcnt) != nullptr);
    CHECK(findPool(*kTestS3Board.mcu, PeripheralKind::Pcnt)->peripheral == PeripheralKind::Pcnt);
    CHECK(findPool(*kTestS3Board.mcu, PeripheralKind::Timer) == nullptr);
    CHECK(findPool(*kTestH7Board.mcu, PeripheralKind::Timer) == nullptr); // fixed-AF: no pools
    CHECK(findPool(kWideMcu, PeripheralKind::Ledc) == &kWidePools[1]);

    CHECK(findOverlay(kTestS3Board, 19U) == &kTestS3Overlays[0]);
    CHECK(findOverlay(kTestS3Board, 0U) == &kTestS3Overlays[16]);
    CHECK(findOverlay(kTestS3Board, 1U) == nullptr);
    CHECK(findOverlay(kWideBoard, 0U) == nullptr);
}

TEST_CASE("hwcaps checker: explicit units are required when asked (multi_controller/D-87)")
{
    CheckOptions strict;
    strict.require_explicit_units = true;

    // An S3 motor without its MCPWM unit: picked by default, refused when strict.
    const std::array no_unit{PinClaimRequest{1U, PinFunction::MotorPwm, 0U, PeripheralKind::None, kNoUnit, kNoUnit,
                                             25000U}};
    CHECK(checkInstance(kTestS3Board, {0U, no_unit}).ok());
    const CheckResult r = checkInstance(kTestS3Board, {0U, no_unit}, strict);
    CHECK(r.conflict == ConflictKind::UnitRequired);
    CHECK(r.peripheral == PeripheralKind::Mcpwm);
    CHECK(r.pin == 1U);

    // An LEDC channel needs its timer too.
    const std::array no_timer{PinClaimRequest{1U, PinFunction::ServoPwm, 0U, PeripheralKind::None, 3U, kNoUnit, 50U}};
    CHECK(checkInstance(kTestS3Board, {0U, no_timer}, strict).conflict == ConflictKind::UnitRequired);
    const std::array servo{PinClaimRequest{1U, PinFunction::ServoPwm, 0U, PeripheralKind::None, 3U, 1U, 50U}};
    std::array<ResolvedPin, 1> res{};
    REQUIRE(checkInstance(kTestS3Board, {0U, servo}, strict, res).ok());
    CHECK(res[0].peripheral == PeripheralKind::Ledc);
    CHECK(res[0].unit == 3U);
    CHECK(res[0].sub_unit == 1U);

    // An encoder group on a named PCNT unit; plain GPIO claims need no unit.
    const std::array enc{PinClaimRequest{4U, PinFunction::EncoderA, 1U, PeripheralKind::None, 2U},
                         PinClaimRequest{5U, PinFunction::EncoderB, 1U, PeripheralKind::None, 2U},
                         PinClaimRequest{6U, PinFunction::GpioOut}};
    std::array<ResolvedPin, 3> enc_res{};
    REQUIRE(checkInstance(kTestS3Board, {0U, enc}, strict, enc_res).ok());
    CHECK(enc_res[0].peripheral == PeripheralKind::Pcnt);
    CHECK(enc_res[1].unit == 2U);
    CHECK(enc_res[2].peripheral == PeripheralKind::Gpio);

    // A fixed-AF group without a unit: picked by default, refused when strict.
    const std::array i2c_any{PinClaimRequest{stm32Pin('B', 9), PinFunction::I2cSda, 1U},
                             PinClaimRequest{stm32Pin('B', 8), PinFunction::I2cScl, 1U}};
    CHECK(checkInstance(kTestH7Board, {0U, i2c_any}).ok());
    CHECK(checkInstance(kTestH7Board, {0U, i2c_any}, strict).conflict == ConflictKind::UnitRequired);
    const std::array i2c1{PinClaimRequest{stm32Pin('B', 9), PinFunction::I2cSda, 1U, PeripheralKind::None, 1U},
                          PinClaimRequest{stm32Pin('B', 8), PinFunction::I2cScl, 1U, PeripheralKind::None, 1U}};
    CHECK(checkInstance(kTestH7Board, {0U, i2c1}, strict).ok());
}

TEST_CASE("hwcaps checker: sub-units exist only on frequency-unit pools")
{
    // MCPWM units own their frequency.
    const std::array mcpwm_sub{PinClaimRequest{1U, PinFunction::MotorPwm, 0U, PeripheralKind::None, 0U, 0U, 25000U}};
    CHECK(checkInstance(kTestS3Board, {0U, mcpwm_sub}).conflict == ConflictKind::InvalidUnit);
    // The S3 has LEDC timers 0..3.
    const std::array bad_timer{PinClaimRequest{1U, PinFunction::ServoPwm, 0U, PeripheralKind::None, 0U, 4U, 50U}};
    CHECK(checkInstance(kTestS3Board, {0U, bad_timer}).conflict == ConflictKind::InvalidUnit);
    // STM32 timers have none.
    const std::array h7_sub{PinClaimRequest{stm32Pin('A', 8), PinFunction::ServoPwm, 0U, PeripheralKind::None, 1U, 0U,
                                            50U}};
    const CheckResult r = checkInstance(kTestH7Board, {0U, h7_sub});
    CHECK(r.conflict == ConflictKind::InvalidUnit);
    CHECK(r.unit == 0U);
}

TEST_CASE("hwcaps checker: a LayoutChecker reserves only what is committed (multi_controller/D-88)")
{
    CheckOptions opts;
    opts.require_explicit_units = true;
    opts.extra_reserved_pins.insert(17U);
    const std::array m0{PinClaimRequest{1U, PinFunction::MotorPwm, 0U, PeripheralKind::None, 0U, kNoUnit, 25000U}};
    const std::array m0_pin2{PinClaimRequest{2U, PinFunction::MotorPwm, 0U, PeripheralKind::None, 0U, kNoUnit, 25000U}};
    const std::array m1{PinClaimRequest{1U, PinFunction::MotorPwm, 0U, PeripheralKind::None, 1U, kNoUnit, 25000U}};
    const std::array on_link{PinClaimRequest{17U, PinFunction::GpioOut}};

    LayoutChecker checker;
    CHECK(checker.check({0U, m0}).conflict == ConflictKind::NoSuchPin); // no board yet
    checker.reset(kTestS3Board, opts);
    CHECK(checker.check({0U, on_link}).conflict == ConflictKind::PinReserved);

    // A check that is not committed reserves nothing.
    REQUIRE(checker.check({0U, m0}).ok());
    REQUIRE(checker.check({1U, m0_pin2}).ok());
    checker.commit();
    checker.commit(); // a second commit is a no-op

    const CheckResult busy = checker.check({2U, m0});
    CHECK(busy.conflict == ConflictKind::UnitBusy);
    CHECK(busy.conflict_with_instance == 1U);
    checker.commit(); // nothing pending after a failure
    REQUIRE(checker.check({3U, m1}).ok()); // pin 1 stayed free
    checker.commit();
    const CheckResult taken = checker.check({4U, m1});
    CHECK(taken.conflict == ConflictKind::PinConflict);
    CHECK(taken.conflict_with_instance == 3U);

    // reset() forgets every instance.
    checker.reset(kTestS3Board, opts);
    CHECK(checker.check({0U, m0_pin2}).ok());
}

namespace {

struct TestNeed {
    uint16_t param_id;
    PinFunction function;
    uint8_t group;
    uint16_t unit_param_id;
    uint16_t sub_unit_param_id;
};

uint32_t testValue(uint16_t id)
{
    switch (id) {
        case 1: return 5U;      // servo pin
        case 2: return 6U;      // encoder A
        case 3: return kNoPin;  // encoder B, unset
        case 4: return 7U;      // gpio
        case 9: return 3U;      // encoder unit
        case 14: return 2U;     // servo unit
        case 15: return 1U;     // LEDC timer
        case 20: return 50U;    // frequency
        default: return 0U;
    }
}

} // namespace

TEST_CASE("hwcaps checker: claimsFor builds claims from pin needs")
{
    const std::array<TestNeed, 4> needs{{
        {1U, PinFunction::ServoPwm, 0U, 14U, 15U},
        {2U, PinFunction::EncoderA, 1U, 9U, kNoParamId},
        {3U, PinFunction::EncoderB, 1U, 9U, kNoParamId},
        {4U, PinFunction::GpioOut, 0U, kNoParamId, kNoParamId},
    }};
    std::array<PinClaimRequest, kMaxPinsPerInstance> claims{};
    const size_t n = claimsFor(std::span<const TestNeed>(needs), 20U, testValue, claims);
    REQUIRE(n == 4U);
    CHECK(claims[0].pin == 5U);
    CHECK(claims[0].fn == PinFunction::ServoPwm);
    CHECK(claims[0].unit == 2U);
    CHECK(claims[0].sub_unit == 1U);
    CHECK(claims[0].frequency_hz == 50U);
    CHECK(claims[1].group == 1U);
    CHECK(claims[1].unit == 3U);
    CHECK(claims[1].sub_unit == kNoUnit);
    CHECK(claims[1].frequency_hz == 0U);
    CHECK(claims[2].pin == kNoPin);
    CHECK(claims[3].unit == kNoUnit);

    CheckOptions strict;
    strict.require_explicit_units = true;
    CHECK(checkInstance(kTestS3Board, {0U, std::span<const PinClaimRequest>(claims.data(), n)}, strict).ok());

    // No frequency param; an output span too small.
    CHECK(claimsFor(std::span<const TestNeed>(needs), kNoParamId, testValue, claims) == 4U);
    CHECK(claims[0].frequency_hz == 0U);
    std::array<PinClaimRequest, 3> small{};
    CHECK(claimsFor(std::span<const TestNeed>(needs), 20U, testValue, small) == 0U);
}

TEST_CASE("hwcaps checker: zero heap allocations on the checks and a LayoutChecker")
{
    const std::array i2c1{PinClaimRequest{stm32Pin('B', 9), PinFunction::I2cSda, 1U, PeripheralKind::I2c, 1U},
                          PinClaimRequest{stm32Pin('B', 8), PinFunction::I2cScl, 1U, PeripheralKind::I2c, 1U}};
    const std::array pwm1{PinClaimRequest{stm32Pin('A', 8), PinFunction::MotorPwm, 0U, PeripheralKind::Timer, 1U,
                                          kNoUnit, 25000U},
                          PinClaimRequest{stm32Pin('B', 0), PinFunction::GpioOut}};
    const std::array insts{InstanceRequest{0U, i2c1}, InstanceRequest{1U, pwm1}};
    std::array<CheckResult, 2> out{};
    std::array<ResolvedPin, 2> resolved{};
    static LayoutChecker checker;

    const uint64_t before = core_os::realtimeViolations();
    const bool prev = core_os::enterRealtime(true);
    const CheckResult single = checkInstance(kTestH7Board, insts[0], {}, resolved);
    const size_t failed = checkLayout(checker, kTestH7Board, insts, out);
    const bool uart_ok = isValidUartLink(kTestS3Board, 43U, 44U);
    checker.reset(kTestH7Board);
    const CheckResult first = checker.check(insts[0], resolved);
    checker.commit();
    const CheckResult second = checker.check(insts[1]);
    core_os::leaveRealtime(prev);

    CHECK(core_os::realtimeViolations() == before);
    CHECK(single.ok());
    CHECK(failed == 0U);
    CHECK(uart_ok);
    CHECK(first.ok());
    CHECK(second.ok());

    // Empty LayoutState stays constexpr so checkInstance() keeps its ~2 KB state
    // in flash rather than on a task stack (M14 B7).
    static constexpr detail::LayoutState kEmpty{};
    CHECK(kEmpty.unit_count == 0U);
    CHECK(kEmpty.freq_count == 0U);
    CHECK(kEmpty.pin_owner[0] == kNoInstance);
    CHECK(kEmpty.pin_owner[255] == kNoInstance);
}

namespace {

/// A fixed-AF MCU of its own: timer pins on two units and an SPI pool with a chip select limit.
constexpr PinAltFunc timerPwm(uint8_t unit, uint8_t channel, uint8_t alt_func)
{
    return {PinFunction::MotorPwm, PeripheralKind::Timer, unit, channel, alt_func};
}

/// Timer 1 twice, then timer 2.
constexpr std::array<PinAltFunc, 3> kTwiceAfs{timerPwm(1U, 1U, 1U), timerPwm(1U, 3U, 2U), timerPwm(2U, 1U, 3U)};
constexpr std::array<PinAltFunc, 2> kChannel2Afs{timerPwm(1U, 2U, 1U), timerPwm(2U, 2U, 3U)};
constexpr std::array<PinAltFunc, 1> kUnit1Ch1Afs{timerPwm(1U, 1U, 1U)};
constexpr std::array<PinAltFunc, 1> kUnit1Ch2Afs{timerPwm(1U, 2U, 1U)};
constexpr std::array<PinAltFunc, 1> kUnit2Ch2Afs{timerPwm(2U, 2U, 3U)};
constexpr std::array<PinAltFunc, 1> kNoChannelAAfs{{{PinFunction::EncoderA, PeripheralKind::Timer, 3U, kNoChannel, 1U}}};
constexpr std::array<PinAltFunc, 1> kNoChannelBAfs{{{PinFunction::EncoderB, PeripheralKind::Timer, 3U, kNoChannel, 1U}}};
constexpr std::array<PinAltFunc, 1> kSclkAfs{{{PinFunction::SpiSclk, PeripheralKind::Spi, 1U, 0U, 5U}}};
/// Timers 1 to 17, one more than the candidates that a group tries.
constexpr std::array<PinAltFunc, 17> kManyAfs = [] {
    std::array<PinAltFunc, 17> afs{};
    for (uint8_t i = 0; i < afs.size(); ++i) {
        afs[i] = timerPwm(static_cast<uint8_t>(i + 1U), 1U, 1U);
    }
    return afs;
}();
constexpr std::array<PinDesc, 13> kFixedPins{{
    {0U, "twice", pin_flag::kNone, kTwiceAfs},
    {1U, "ch2", pin_flag::kNone, kChannel2Afs},
    {2U, "u1ch1", pin_flag::kNone, kUnit1Ch1Afs},
    {3U, "u1ch2", pin_flag::kNone, kUnit1Ch2Afs},
    {4U, "u2ch2", pin_flag::kNone, kUnit2Ch2Afs},
    {5U, "nochA", pin_flag::kNone, kNoChannelAAfs},
    {6U, "nochB", pin_flag::kNone, kNoChannelBAfs},
    {7U, "sclk", pin_flag::kNone, kSclkAfs},
    {8U, "many", pin_flag::kNone, kManyAfs},
    {9U, "io9"},
    {10U, "io10"},
    {11U, "io11"},
    {12U, "io12"},
}};
constexpr std::array<uint8_t, 1> kFixedCsLimits{2U};
constexpr std::array<PeripheralPool, 1> kFixedPools{{{PeripheralKind::Spi, 1U, 1U, 0U, 0U, true, kFixedCsLimits}}};
const Mcu kFixedMcu{McuKind::Unknown, "fixed", 1U, 0U, 0U, false, 0U, kFixedPins, kFixedPools};
const Board kFixedBoard{BoardId::Unknown, "fixed", &kFixedMcu, LinkTransport::None, kNoPin, kNoPin, kNoPin, 0U, {}};

/// The whole result, for a claim that fails.
void checkFails(const CheckResult &r, ConflictKind kind, uint8_t claim, uint8_t pin, PeripheralKind peripheral,
                uint8_t unit, uint8_t with = kNoInstance)
{
    CHECK(r.conflict == kind);
    CHECK(r.claim_index == claim);
    CHECK(r.pin == pin);
    CHECK(r.peripheral == peripheral);
    CHECK(r.unit == unit);
    CHECK(r.conflict_with_instance == with);
}

} // namespace

TEST_CASE("hwcaps checker: a fixed-AF group is of one peripheral and one unit")
{
    const uint8_t pa6 = stm32Pin('A', 6), pb3 = stm32Pin('B', 3), pb8 = stm32Pin('B', 8);
    // A timer and an I2C pin.
    const std::array mixed{PinClaimRequest{pa6, PinFunction::EncoderA, 1U}, PinClaimRequest{pb8, PinFunction::I2cScl, 1U}};
    checkFails(checkInstance(kTestH7Board, {0U, mixed}), ConflictKind::GroupMismatch, 1U, pb8, PeripheralKind::I2c, kNoUnit);
    // Two units, each right for its own pin.
    const std::array units{PinClaimRequest{pa6, PinFunction::EncoderA, 1U, PeripheralKind::Timer, 3U},
                           PinClaimRequest{pb3, PinFunction::EncoderB, 1U, PeripheralKind::Timer, 2U}};
    checkFails(checkInstance(kTestH7Board, {0U, units}), ConflictKind::GroupMismatch, 1U, pb3, PeripheralKind::Timer, 2U);
    // No unit named: the pins have none in common, reported without one.
    const std::array none{PinClaimRequest{pa6, PinFunction::EncoderA, 1U}, PinClaimRequest{pb3, PinFunction::EncoderB, 1U}};
    checkFails(checkInstance(kTestH7Board, {0U, none}), ConflictKind::GroupMismatch, 1U, pb3, PeripheralKind::Timer, kNoUnit);
    // A unit named by the second member alone counts for both.
    std::array one = units;
    one[0].unit = kNoUnit;
    checkFails(checkInstance(kTestH7Board, {0U, one}), ConflictKind::GroupMismatch, 0U, pa6, PeripheralKind::Timer, 2U);
}

TEST_CASE("hwcaps checker: chip selects alone name no unit; a unit's chip selects are limited")
{
    const auto cs = [](uint8_t pin, uint8_t unit) {
        return PinClaimRequest{pin, PinFunction::SpiCs, 1U, PeripheralKind::None, unit};
    };
    // A chip select fits any pin, so a group of them can't pick a unit; a named one is enough.
    const std::array picked{cs(9U, kNoUnit), cs(10U, kNoUnit)};
    checkFails(checkInstance(kFixedBoard, {0U, picked}), ConflictKind::PinFunction, 0U, 9U, PeripheralKind::Spi, kNoUnit);
    CheckOptions strict;
    strict.require_explicit_units = true;
    checkFails(checkInstance(kFixedBoard, {0U, picked}, strict), ConflictKind::UnitRequired, 0U, 9U, PeripheralKind::Spi, kNoUnit);
    const std::array named{cs(9U, 1U), cs(10U, 1U)};
    CHECK(checkInstance(kFixedBoard, {0U, named}, strict).ok());

    // The third chip select of unit 1.
    const std::array bus{PinClaimRequest{7U, PinFunction::SpiSclk, 1U}, cs(9U, kNoUnit), cs(10U, kNoUnit), cs(11U, kNoUnit)};
    std::array<ResolvedPin, 3> resolved{};
    REQUIRE(checkInstance(kFixedBoard, {0U, std::span(bus).first(3)}, {}, resolved).ok());
    CHECK(resolved[0].alt_func == 5U);
    CHECK(resolved[2].unit == 1U);
    CHECK(resolved[2].channel == kNoChannel);
    CHECK(resolved[2].alt_func == kNoAltFunc);
    checkFails(checkInstance(kFixedBoard, {0U, bus}), ConflictKind::CsLimit, 3U, 11U, PeripheralKind::Spi, 1U);
}

TEST_CASE("hwcaps checker: a fixed-AF group takes the first unit that is free, and leaves no trace of the others")
{
    const auto pwm = [](uint8_t pin, uint8_t group = kNoGroup, uint32_t hz = 0U) {
        return PinClaimRequest{pin, PinFunction::MotorPwm, group, PeripheralKind::None, kNoUnit, kNoUnit, hz};
    };
    LayoutChecker checker;
    std::array<ResolvedPin, 2> resolved{};
    const auto claims = [&](uint8_t caller, std::span<const PinClaimRequest> request) {
        const CheckResult r = checker.check({caller, request}, resolved);
        checker.commit();
        return r;
    };
    checker.reset(kFixedBoard);
    // Timer 1's channel 2 is taken, so the group goes to timer 2.
    REQUIRE(claims(0U, std::array{pwm(3U)}).ok());
    REQUIRE(claims(1U, std::array{pwm(0U, 1U), pwm(1U, 1U)}).ok());
    CHECK(resolved[0].unit == 2U);
    CHECK(resolved[0].alt_func == 3U);
    CHECK(resolved[1].unit == 2U);
    CHECK(resolved[1].channel == 2U);
    // Timer 1's channel 1, which the group tried first, is still free.
    CHECK(claims(2U, std::array{pwm(2U)}).ok());

    // With both timers' channel 2 taken it fails, and names the first one's owner.
    checker.reset(kFixedBoard);
    REQUIRE(claims(4U, std::array{pwm(3U)}).ok());
    REQUIRE(claims(5U, std::array{pwm(4U)}).ok());
    checkFails(claims(6U, std::array{pwm(0U, 1U), pwm(1U, 1U)}), ConflictKind::ChannelConflict, 1U, 1U,
               PeripheralKind::Timer, 1U, 4U);
    // Timer 1 is on two of this pin's functions and is tried once, with the first.
    REQUIRE(claims(7U, std::array{pwm(0U)}).ok());
    CHECK(resolved[0].unit == 1U);
    CHECK(resolved[0].alt_func == 1U);
}

TEST_CASE("hwcaps checker: a fixed-AF group tries at most 16 units")
{
    std::array<ReservedUnit, 16> reserved{};
    for (uint8_t i = 0; i < reserved.size(); ++i) {
        reserved[i] = {PeripheralKind::Timer, static_cast<uint8_t>(i + 1U), "reserved"};
    }
    Board board = kFixedBoard;
    board.reserved_units = reserved;
    std::array claim{PinClaimRequest{8U, PinFunction::MotorPwm}};
    checkFails(checkInstance(board, {0U, claim}), ConflictKind::InvalidUnit, 0U, 8U, PeripheralKind::Timer, 1U);
    claim[0].unit = 17U;
    CHECK(checkInstance(board, {0U, claim}).ok());
    // With 15 reserved it takes the 16th.
    board.reserved_units = std::span(reserved).first(15);
    claim[0].unit = kNoUnit;
    std::array<ResolvedPin, 1> resolved{};
    REQUIRE(checkInstance(board, {0U, claim}, {}, resolved).ok());
    CHECK(resolved[0].unit == 16U);
}

TEST_CASE("hwcaps checker: timer functions without a channel don't collide; a short result span is filled as far as it goes")
{
    const std::array encoder{PinClaimRequest{5U, PinFunction::EncoderA, 1U}, PinClaimRequest{6U, PinFunction::EncoderB, 1U}};
    std::array<ResolvedPin, 2> resolved{};
    resolved[1].pin = 77U;
    REQUIRE(checkInstance(kFixedBoard, {0U, encoder}, {}, std::span(resolved).first(1)).ok());
    CHECK(resolved[0].pin == 5U);
    CHECK(resolved[0].unit == 3U);
    CHECK(resolved[0].channel == kNoChannel);
    CHECK(resolved[1].pin == 77U);
}
