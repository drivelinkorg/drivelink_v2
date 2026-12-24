// The F411 aux target's pure parts: the clock plan's checks, the ROM DFU
// serial the console prints, the session id's noise mix, and the board files against aux_common's
// checks, the generated F411 aux boards and the STM32 TIM driver's limits.

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "doctest.h"

#include "aux_f411/clock_plan.hpp"
#include "aux_f411/dfu_serial.hpp"
#include "aux_f411/session_seed.hpp"
#include "aux_test/fake_hal.hpp"
#include "aux_test/test_boards.hpp"
#include "boards/blackpill.hpp"
#include "drivelink/aux_common/link_slave.hpp"
#include "drivelink/hwcaps/registry.hpp"
#include "stm32_tim/tim_math.hpp"

using aux_f411::ClockError;
using aux_f411::ClockPlan;
using aux_f411::VoltageScale;
using aux_f411::validateClockPlan;

TEST_CASE("F411 clock plan gives 96 MHz, 48 MHz USB and 3 wait states")
{
    const auto clocks = aux_f411::kClocks;
    CHECK(clocks.valid);
    CHECK(clocks.sysclk_hz == 96'000'000u);
    CHECK(clocks.hclk_hz == 96'000'000u);
    CHECK(clocks.pclk1_hz == 48'000'000u);
    CHECK(clocks.pclk2_hz == 96'000'000u);
    CHECK(clocks.apb1_tim_hz == 96'000'000u);
    CHECK(clocks.apb2_tim_hz == 96'000'000u);
    CHECK(clocks.usb_hz == 48'000'000u);
    CHECK(clocks.flash_wait_states == 3u);
}

TEST_CASE("F411 clock plan rejects plans outside the RM0383 limits")
{
    const auto error = [](auto change) {
        ClockPlan plan = aux_f411::kClockPlan;
        change(plan);
        return validateClockPlan(plan).error;
    };
    CHECK(error([](ClockPlan& p) { p.hse_hz = 27'000'000u; }) == ClockError::InvalidHse);
    CHECK(error([](ClockPlan& p) { p.hse_hz = 3'000'000u; }) == ClockError::InvalidHse);
    CHECK(error([](ClockPlan& p) { p.pll.p = 3u; }) == ClockError::InvalidPll);
    CHECK(error([](ClockPlan& p) { p.pll.q = 16u; }) == ClockError::InvalidPll);
    CHECK(error([](ClockPlan& p) { p.pll.m = 50u; }) == ClockError::InvalidVcoInput);
    CHECK(error([](ClockPlan& p) { p.pll.m = 24u; }) == ClockError::InvalidVcoInput);
    CHECK(error([](ClockPlan& p) { p.pll.n = 440u; }) == ClockError::InvalidPll);
    CHECK(error([](ClockPlan& p) { p.pll.n = 90u; }) == ClockError::InvalidVcoOutput);
    CHECK(error([](ClockPlan& p) { p.hpre = 3u; }) == ClockError::InvalidDivider);
    CHECK(error([](ClockPlan& p) { p.vos = VoltageScale::Scale2; }) == ClockError::HclkExceeded);
    CHECK(error([](ClockPlan& p) { p.ppre1 = 1u; }) == ClockError::Apb1Exceeded);
    CHECK(error([](ClockPlan& p) { p.pll.q = 5u; }) == ClockError::InvalidUsbClock);
    // 100 MHz SYSCLK is in range but leaves no 48 MHz USB clock.
    CHECK(error([](ClockPlan& p) { p.pll.n = 200u; }) == ClockError::InvalidUsbClock);
}

TEST_CASE("F411 flash wait states follow HCLK")
{
    CHECK(aux_f411::detail::flashWaitStates(16'000'000u) == 0u);
    CHECK(aux_f411::detail::flashWaitStates(30'000'000u) == 0u);
    CHECK(aux_f411::detail::flashWaitStates(48'000'000u) == 1u);
    CHECK(aux_f411::detail::flashWaitStates(84'000'000u) == 2u);
    CHECK(aux_f411::detail::flashWaitStates(100'000'000u) == 3u);
}

TEST_CASE("F411 DFU serial matches the derivation bench_fw.py uses")
{
    // The H723 bench board's UID and the serial its ROM DFU reports: the
    // same derivation as tools/bench_fw.py stm32_dfu_serial().
    constexpr std::array<uint8_t, aux_f411::kUidBytes> uid{
        0x13, 0x00, 0x3B, 0x00, 0x02, 0x51, 0x35, 0x30, 0x36, 0x34, 0x38, 0x35};
    const auto serial = aux_f411::dfuSerial(uid);
    CHECK(std::string_view(serial.data()) == "357334493035");
    CHECK(serial.back() == '\0');
}

namespace {

namespace hw = drivelink::hwcaps;
namespace link = drivelink::protocol::aux_link;
using aux_f411::F411Board;

/// The board's transport pins, in the slave driver's order.
bool transportPinsAre(const F411Board &b, std::span<const uint8_t> pins)
{
    return std::ranges::equal(b.board.transport_pins, pins);
}

const hw::PinAltFunc *altFunc(uint8_t code, hw::PinFunction fn, hw::PeripheralKind peripheral, uint8_t unit)
{
    const hw::PinDesc *pin = hw::findPin(hw::kMcuStm32f411ceux, code);
    return pin == nullptr ? nullptr : hw::findAltFunc(*pin, fn, unit, peripheral);
}

void checkF411Board(const F411Board &s, const hw::Board &hb, hw::LinkTransport transport)
{
    CAPTURE(s.name);
    const drivelink::aux_common::Board &b = s.board;
    CHECK(checkBoard(b) == drivelink::aux_common::BoardError::None);
    CHECK(b.hardware == &hb);
    CHECK(hb.link_transport == transport);
    CHECK(hb.mcu == &hw::kMcuStm32f411ceux);
    CHECK(b.driver_enable_pin == hw::stm32Pin('A', 10));
    CHECK(b.max_channels == link::kMaxChannels);
    // The transport pins are the board table's link-only pins, all of them.
    size_t link_only = 0;
    for (const hw::PinOverlay &ov : hb.overlays) {
        if ((ov.flags & hw::pin_flag::kLinkOnly) != 0U) {
            ++link_only;
            CHECK(std::find(b.transport_pins.begin(), b.transport_pins.end(), ov.code) != b.transport_pins.end());
        }
    }
    CHECK(link_only == b.transport_pins.size());
    // Pulled up at reset (RM0383): outputs refused.
    for (uint8_t pin : {hw::stm32Pin('A', 15), hw::stm32Pin('B', 4)}) {
        CHECK((hw::pinFlags(hb, pin) & hw::pin_flag::kUnsafeAtReset) != 0U);
    }
    // Driver enable and both straps stay out of the pin table on both builds.
    for (uint8_t pin : {hw::stm32Pin('A', 10), hw::stm32Pin('B', 0), hw::stm32Pin('B', 1)}) {
        CHECK_FALSE(hw::isModulePinAllowed(hb, pin));
    }
}

} // namespace

TEST_CASE("F411 boards: both Black Pill boards pass the board checks and match their hwcaps boards")
{
    struct Case {
        F411Board board;
        const hw::Board *hardware;
        hw::LinkTransport transport;
    };
    const std::array cases{
        Case{aux_f411::blackpill::blackpillSpi(), &hw::kBoardWeactBlackpillF411AuxSpi, hw::LinkTransport::SpiSlave},
        Case{aux_f411::blackpill::blackpillI2c(), &hw::kBoardWeactBlackpillF411AuxI2c, hw::LinkTransport::I2cSlave},
    };
    for (const Case &c : cases) {
        checkF411Board(c.board, *c.hardware, c.transport);
    }
}

TEST_CASE("F411 boards: transport pins match the slave driver pins")
{
    const F411Board spi = aux_f411::blackpill::blackpillSpi();
    CHECK(spi.board.transport == link::Transport::Spi);
    const std::array<uint8_t, 4> spi_pins{spi.spi.nss, spi.spi.sck, spi.spi.miso, spi.spi.mosi};
    CHECK(transportPinsAre(spi, spi_pins));
    CHECK(spi.spi.nss == hw::stm32Pin('B', 12));
    CHECK(spi.spi.sck == hw::stm32Pin('B', 13));
    CHECK(spi.spi.miso == hw::stm32Pin('B', 14));
    CHECK(spi.spi.mosi == hw::stm32Pin('B', 15));
    CHECK(spi.spi.unit == 2);
    CHECK(spi.spi.mode == 0);
    // Each pin's AF for SPI2 in the MCU table (ST's open pin data).
    const std::array functions{hw::PinFunction::SpiNss, hw::PinFunction::SpiSclk, hw::PinFunction::SpiMiso,
                               hw::PinFunction::SpiMosi};
    for (size_t i = 0; i < spi_pins.size(); ++i) {
        CAPTURE(i);
        const hw::PinAltFunc *af = altFunc(spi_pins[i], functions[i], hw::PeripheralKind::Spi, spi.spi.unit);
        REQUIRE(af != nullptr);
        CHECK(af->alt_func == spi.spi.af);
    }

    CHECK(hw::linkPin(*spi.board.hardware, hw::PinFunction::SpiNss) == spi.spi.nss);
    CHECK(hw::linkPin(*spi.board.hardware, hw::PinFunction::SpiSclk) == spi.spi.sck);
    CHECK(hw::linkPin(*spi.board.hardware, hw::PinFunction::SpiMosi) == spi.spi.mosi);
    CHECK(hw::linkPin(*spi.board.hardware, hw::PinFunction::SpiMiso) == spi.spi.miso);

    const F411Board i2c = aux_f411::blackpill::blackpillI2c();
    CHECK(hw::linkPin(*i2c.board.hardware, hw::PinFunction::I2cSda) == i2c.i2c.sda);
    CHECK(hw::linkPin(*i2c.board.hardware, hw::PinFunction::I2cScl) == i2c.i2c.scl);
    CHECK(i2c.board.transport == link::Transport::I2c);
    const std::array<uint8_t, 2> i2c_pins{i2c.i2c.scl, i2c.i2c.sda};
    CHECK(transportPinsAre(i2c, i2c_pins));
    CHECK(i2c.i2c.unit == 2);
    const hw::PinAltFunc *scl = altFunc(i2c.i2c.scl, hw::PinFunction::I2cScl, hw::PeripheralKind::I2c, i2c.i2c.unit);
    const hw::PinAltFunc *sda = altFunc(i2c.i2c.sda, hw::PinFunction::I2cSda, hw::PeripheralKind::I2c, i2c.i2c.unit);
    REQUIRE(scl != nullptr);
    REQUIRE(sda != nullptr);
    CHECK(scl->alt_func == i2c.i2c.scl_af);
    CHECK(sda->alt_func == i2c.i2c.sda_af);
    CHECK(i2c.i2c.clock_hz == 400000);
    CHECK(aux_f411::blackpill::blackpillI2c(100000).i2c.clock_hz == 100000);
}

TEST_CASE("F411 images: each link image builds its board at its clock (aux_controller/D-20)")
{
    using aux_f411::blackpill::LinkImage;
    const F411Board spi = aux_f411::blackpill::boardFor(LinkImage::Spi);
    CHECK(spi.board.transport == link::Transport::Spi);
    CHECK(std::string(spi.name) == "blackpill-spi");
    const F411Board i2c = aux_f411::blackpill::boardFor(LinkImage::I2c);
    CHECK(i2c.board.transport == link::Transport::I2c);
    CHECK(std::string(i2c.name) == "blackpill-i2c");
    CHECK(i2c.i2c.clock_hz == 400000);
    CHECK(i2c.board.node_id_base == 0x30);
    const F411Board slow = aux_f411::blackpill::boardFor(LinkImage::I2c100kHz);
    CHECK(slow.board.transport == link::Transport::I2c);
    CHECK(slow.i2c.clock_hz == 100000);
    CHECK(slow.board.node_id_base == 0x30);
    // CMake passes the enumerator as a number (DRIVELINK_F411_LINK_IMAGE).
    CHECK(static_cast<int>(LinkImage::Spi) == 0);
    CHECK(static_cast<int>(LinkImage::I2c) == 1);
    CHECK(static_cast<int>(LinkImage::I2c100kHz) == 2);
}

TEST_CASE("F411 boards: node ids for every strap setting, never the ROM bootloader's 0x39")
{
    const F411Board spi = aux_f411::blackpill::blackpillSpi();
    CHECK(spi.board.strap_pins.empty());
    CHECK(nodeId(spi.board, 0) == 0);
    CHECK(nodeId(spi.board, 0xFF) == 0);

    const F411Board i2c = aux_f411::blackpill::blackpillI2c();
    const std::array<uint8_t, 4> expected{0x30, 0x31, 0x32, 0x33};
    for (uint8_t straps = 0; straps < 4; ++straps) {
        CAPTURE(straps);
        CHECK(nodeId(i2c.board, straps) == expected[straps]);
        CHECK(nodeId(i2c.board, straps) != aux_f411::blackpill::kRomBootloaderI2cAddress);
        // Clear of the S3 aux's 0x28..0x2B.
        CHECK((nodeId(i2c.board, straps) < 0x28 || nodeId(i2c.board, straps) > 0x2B));
    }
    CHECK(nodeId(i2c.board, 0xFF) == 0x33);

    aux_test::FakeHal hal;
    hal.straps = 0b11;
    drivelink::aux_common::SlaveIdentity id;
    drivelink::aux_common::LinkSlave slave(i2c.board, id, hal);
    CHECK(slave.init(0) == drivelink::aux_common::BoardError::None);
    CHECK(slave.nodeId() == 0x33);
}

TEST_CASE("F411 boards: the limits are what the STM32 TIM driver serves at 96 MHz")
{
    const auto &limits = aux_f411::blackpill::kLimits;
    const uint32_t timer_hz = aux_f411::kClocks.apb1_tim_hz;
    CHECK(timer_hz == aux_f411::kClocks.apb2_tim_hz); // every F411 timer at one clock
    // The longest glitch is the longest filter, not capped; one more is.
    const stm32_tim::InputFilter longest = stm32_tim::inputFilterFor(timer_hz, limits.glitch_max_ns);
    CHECK_FALSE(longest.capped);
    CHECK(longest.applied_ns >= limits.glitch_max_ns);
    CHECK(stm32_tim::inputFilterFor(timer_hz, limits.glitch_max_ns + 1U).capped);
    // Motor PWM: both ends make a 16-bit time base; 100 kHz keeps 960 steps.
    const auto fast = stm32_tim::timeBaseFor(timer_hz, limits.motor_freq_max_hz, 0xFFFF);
    REQUIRE(fast.has_value());
    CHECK(fast->prescaler == 0U);
    CHECK(fast->period() == 960U);
    CHECK(stm32_tim::timeBaseFor(timer_hz, limits.motor_freq_min_hz, 0xFFFF).has_value());
    // Servo: 50..333 Hz on a 16-bit timer.
    CHECK(stm32_tim::timeBaseFor(timer_hz, limits.servo_freq_min_hz, 0xFFFF).has_value());
    CHECK(stm32_tim::timeBaseFor(timer_hz, limits.servo_freq_max_hz, 0xFFFF).has_value());
    CHECK(limits.control_min_hz == 125);
    CHECK(limits.control_max_hz == 1000);
}

TEST_CASE("F411 session id: every noise source and the UID change it; never 0, never the last one")
{
    using aux_f411::SessionNoise;
    const std::array<uint16_t, 8> adc{0x3A1, 0x3A3, 0x3A0, 0x3A2, 0x5F1, 0x5F0, 0x5F2, 0x5F1};
    const std::array<uint8_t, 12> uid{0x4A, 0x00, 0x26, 0x00, 0x0C, 0x51, 0x34, 0x35, 0x30, 0x37, 0x34, 0x35};
    const SessionNoise base{adc, 123456U, 789U, uid};
    const uint32_t h = aux_f411::mixSessionNoise(base);
    CHECK(h == aux_f411::mixSessionNoise(base)); // deterministic

    // One ADC LSB, one clock cycle, one microsecond or one UID bit: a
    // different hash, in both 16-bit halves.
    auto adc2 = adc;
    adc2[3] ^= 1U;
    auto uid2 = uid;
    uid2[11] ^= 1U;
    const std::array changed{
        aux_f411::mixSessionNoise({adc2, 123456U, 789U, uid}),
        aux_f411::mixSessionNoise({adc, 123457U, 789U, uid}),
        aux_f411::mixSessionNoise({adc, 123456U, 790U, uid}),
        aux_f411::mixSessionNoise({adc, 123456U, 789U, uid2}),
    };
    for (const uint32_t c : changed) {
        CHECK(c != h);
        CHECK((c & 0xFFFFU) != (h & 0xFFFFU));
        CHECK((c >> 16U) != (h >> 16U));
    }

    // The id itself: never 0 and never the previous boot's.
    const uint16_t id = aux_f411::sessionId(0, base);
    CHECK(id != 0U);
    CHECK(aux_f411::sessionId(id, base) != id);
    // The previous id counts only behind its magic (garbage after power-on).
    CHECK(aux_f411::previousSession(aux_f411::kSessionMagic, 0x1234U) == 0x1234U);
    CHECK(aux_f411::previousSession(0xDEADBEEFU, 0x1234U) == 0U);
}
