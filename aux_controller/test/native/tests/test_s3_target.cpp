// The S3 aux target's board files, against aux_common's checks, the S3
// devkit's hwcaps board and the generated aux devkit boards. The shared pure
// helpers it uses have their own tests (test_identity.cpp,
// test_control_timer.cpp, test_exchange_start.cpp, test_hal_math.cpp).

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>

#include "doctest.h"

#include "aux_test/fake_hal.hpp"
#include "aux_test/test_boards.hpp"
#include "boards/devkit.hpp"
#include "drivelink/aux_common/link_slave.hpp"
#include "drivelink/hwcaps/registry.hpp"

using namespace aux_test;
using aux_s3::S3Board;
namespace hw = drivelink::hwcaps;

namespace {

void checkS3Board(const S3Board &s, const hw::Board &hb, hw::LinkTransport transport)
{
    CAPTURE(s.name);
    const Board &b = s.board;
    CHECK(checkBoard(b) == BoardError::None);
    CHECK(b.hardware == &hb);
    CHECK(hb.link_transport == transport);
    for (uint8_t pin : std::initializer_list<uint8_t>{0, 3, 45, 46}) {
        CHECK((hw::pinFlags(hb, pin) & hw::pin_flag::kUnsafeAtReset) != 0U);
    }
    for (uint8_t pin : std::initializer_list<uint8_t>{4, 5, 10, 11, 12, 13, 14, 15, 16, 38, 48}) {
        CHECK_FALSE(hw::isModulePinAllowed(hb, pin));
    }
    REQUIRE(hw::findPool(*hb.mcu, hw::PeripheralKind::Mcpwm) != nullptr);
    CHECK(hw::findPool(*hb.mcu, hw::PeripheralKind::Mcpwm)->unit_count == 6);
    REQUIRE(hw::findPool(*hb.mcu, hw::PeripheralKind::Ledc) != nullptr);
    CHECK(hw::findPool(*hb.mcu, hw::PeripheralKind::Ledc)->unit_count == 8);
    CHECK(hw::findPool(*hb.mcu, hw::PeripheralKind::Ledc)->freq_unit_count == 4);
    REQUIRE(hw::findPool(*hb.mcu, hw::PeripheralKind::Pcnt) != nullptr);
    CHECK(hw::findPool(*hb.mcu, hw::PeripheralKind::Pcnt)->unit_count == 4);
}

} // namespace

TEST_CASE("s3 boards: both devkit boards pass the board checks and match their hwcaps boards")
{
    checkS3Board(aux_s3::devkit::devkitSpi(), hw::kBoardEsp32s3AuxDevkitSpi, hw::LinkTransport::SpiSlave);
    checkS3Board(aux_s3::devkit::devkitI2c(), hw::kBoardEsp32s3AuxDevkitI2c, hw::LinkTransport::I2cSlave);
}

TEST_CASE("s3 control scheduler: mixed rates stay on their deadlines across clock wrap")
{
    const S3Board s = aux_s3::devkit::devkitSpi();
    const auto req = request({closedLoop(1, 2, 6, 7, 1000), closedLoop(8, 9, 17, 18, 125, link::Telemetry::Basic, 1, 1)});
    Plan plan;
    REQUIRE(checkConfigure(s.board, req, plan).accepted());
    const std::array params{closedLoopParams(), closedLoopParams(1, 1)};
    FakeHal hal;
    ChannelBank bank(hal);
    constexpr TimeUs start = 0xFFFF'FF00U;
    bank.start(plan, start, params);
    CHECK(bank.nextControlDeadline(start) == start + 1000U);
    for (uint32_t step = 1; step <= 7; ++step) {
        CHECK(bank.nextControlDeadline(start + (step - 1U) * 1000U) == start + step * 1000U);
        bank.serviceControl(start + step * 1000U);
        CHECK(bank.controlTiming().ticks == step);
    }
    bank.serviceControl(start + 8350U);
    CHECK(bank.controlTiming().ticks == 9U);
    CHECK(bank.controlTiming().missed == 0U);
    CHECK(bank.controlTiming().max_lateness_us == 350U);
    CHECK(bank.nextControlDeadline(start + 8350U) == start + 9000U);

    // A late sample spans the real elapsed time. Neither channel replays
    // imaginary steps, and each next deadline stays on its own period.
    hal.counts = {4, 8};
    bank.serviceControl(start + 16500U);
    CHECK(bank.controlTiming().ticks == 11U);
    CHECK(bank.controlTiming().missed == 7U);
    CHECK(bank.nextControlDeadline(start + 16500U) == start + 17000U);
    link::CyclicState state;
    bank.readState(state);
    CHECK(state.channels[0].closed_loop.velocity == doctest::Approx(3.083772F));
    CHECK(state.channels[1].closed_loop.velocity == doctest::Approx(6.167544F));
}

TEST_CASE("s3 boards: transport pins match the slave driver pins")
{
    const S3Board spi = aux_s3::devkit::devkitSpi();
    CHECK(spi.board.transport == link::Transport::Spi);
    const std::array<uint8_t, 4> spi_pins{spi.spi.cs, spi.spi.mosi, spi.spi.sclk, spi.spi.miso};
    CHECK(std::equal(spi_pins.begin(), spi_pins.end(), spi.board.transport_pins.begin(),
                     spi.board.transport_pins.end()));
    CHECK(spi.spi.cs == 10); // SPI2's IOMUX pins
    CHECK(spi.spi.mosi == 11);
    CHECK(spi.spi.sclk == 12);
    CHECK(spi.spi.miso == 13);

    const S3Board i2c = aux_s3::devkit::devkitI2c();
    CHECK(i2c.board.transport == link::Transport::I2c);
    const std::array<uint8_t, 2> i2c_pins{i2c.i2c.sda, i2c.i2c.scl};
    CHECK(std::equal(i2c_pins.begin(), i2c_pins.end(), i2c.board.transport_pins.begin(),
                     i2c.board.transport_pins.end()));
    namespace hc = drivelink::hwcaps;
    CHECK(hc::linkPin(*spi.board.hardware, hc::PinFunction::SpiNss) == spi.spi.cs);
    CHECK(hc::linkPin(*spi.board.hardware, hc::PinFunction::SpiSclk) == spi.spi.sclk);
    CHECK(hc::linkPin(*spi.board.hardware, hc::PinFunction::SpiMosi) == spi.spi.mosi);
    CHECK(hc::linkPin(*spi.board.hardware, hc::PinFunction::SpiMiso) == spi.spi.miso);
    CHECK(hc::linkPin(*i2c.board.hardware, hc::PinFunction::I2cSda) == i2c.i2c.sda);
    CHECK(hc::linkPin(*i2c.board.hardware, hc::PinFunction::I2cScl) == i2c.i2c.scl);
    CHECK(i2c.i2c.port <= 1);
    CHECK(i2c.i2c.clock_hz == 400000);
    // The assumed master clock comes from Kconfig (multi_controller/D-167).
    CHECK(aux_s3::devkit::devkitI2c(100000).i2c.clock_hz == 100000);
    CHECK(aux_s3::devkit::kI2cDefaultClockHz == 400000);
    CHECK(aux_s3::devkit::kI2cMinClockHz == 100000);
}

TEST_CASE("s3 boards: node ids for every strap setting")
{
    const S3Board spi = aux_s3::devkit::devkitSpi();
    CHECK(nodeId(spi.board, 0) == 0);
    CHECK(nodeId(spi.board, 0xFF) == 0); // no straps

    const S3Board i2c = aux_s3::devkit::devkitI2c();
    CHECK(nodeId(i2c.board, 0b00) == 0x28);
    CHECK(nodeId(i2c.board, 0b01) == 0x29);
    CHECK(nodeId(i2c.board, 0b10) == 0x2A);
    CHECK(nodeId(i2c.board, 0b11) == 0x2B);

    FakeHal hal;
    hal.straps = 0b10;
    SlaveIdentity id;
    LinkSlave slave(i2c.board, id, hal);
    CHECK(slave.init(0) == BoardError::None);
    CHECK(slave.ready());
    CHECK(slave.nodeId() == 0x2A);
}

TEST_CASE("s3 boards: a full devkit configuration fits the pools")
{
    const S3Board s = aux_s3::devkit::devkitSpi();
    // Every MCPWM operator at two frequencies, two encoders on the unsafe
    // (strapping) pins, which take inputs, and two servos: 10 channels.
    const auto full = request({
        motor(1, 2, 25000), motor(6, 7, 25000, 1), motor(8, 9, 20000, 2), motor(17, 18, 20000, 3), motor(21, 39, 25000, 4),
        motor(40, 41, 25000, 5), encoder(0, 3, 1000), encoder(45, 46, 1000, 1), servo(42, 50), servo(47, 50, 1, 0),
    });
    Plan plan;
    const link::ConfigureResponse r = checkConfigure(s.board, full, plan);
    CHECK(r.accepted());
    // The S3 HAL opens each driver on the unit the plan resolved (multi_controller/D-68): the
    // MCPWM units 0..5, PCNT 0..3 and LEDC channels 0..7, each once, and a
    // servo's LEDC timer is its frequency slot.
    REQUIRE(plan.count == 10U);
    std::array<bool, 6> mcpwm{};
    std::array<bool, 4> pcnt{};
    std::array<bool, 8> ledc{};
    const auto take = [](auto &used, uint8_t unit) {
        REQUIRE(unit < used.size());
        CHECK_FALSE(used[unit]);
        used[unit] = true;
    };
    for (size_t i = 0; i < 6; ++i) {
        take(mcpwm, plan.channels[i].pins[0].unit);
    }
    for (size_t i = 6; i < 8; ++i) {
        take(pcnt, plan.channels[i].pins[0].unit);
        CHECK(plan.channels[i].pins[1].unit == plan.channels[i].pins[0].unit);
    }
    for (size_t i = 8; i < 10; ++i) {
        take(ledc, plan.channels[i].pins[0].unit);
        CHECK(plan.channels[i].pins[0].sub_unit < 4U);
    }
    CHECK(plan.channels[8].pins[0].sub_unit == plan.channels[9].pins[0].sub_unit); // both 50 Hz

    // Outputs on the unsafe pins are refused.
    const auto unsafe = request({motor(0, 3, 25000), servo(45, 50), motor(1, 46, 25000)});
    const link::ConfigureResponse u = checkConfigure(s.board, unsafe, plan);
    CHECK(u.results[0] == link::ConfigResult::UnsafePin);
    CHECK(u.results[1] == link::ConfigResult::UnsafePin);
    CHECK(u.results[2] == link::ConfigResult::UnsafePin); // DIR is an output too

    // The seventh motor finds no MCPWM operator.
    const auto motors = request({motor(1, 2), motor(6, 7, 20000, 1), motor(8, 9, 20000, 2),
                                 motor(17, 18, 20000, 3), motor(21, 39, 20000, 4),
                                 motor(40, 41, 20000, 5), motor(42, 47, 20000, 6)});
    const link::ConfigureResponse m = checkConfigure(s.board, motors, plan);
    CHECK(m.results[5] == link::ConfigResult::Ok);
    CHECK(m.results[6] == link::ConfigResult::OutOfRange);

    // Eight servos on four frequencies fit; a ninth finds no LEDC channel.
    const auto servos = request({servo(1, 50), servo(2, 50, 1, 0), servo(6, 100, 2, 1), servo(7, 100, 3, 1),
                                 servo(8, 200, 4, 2), servo(9, 200, 5, 2), servo(17, 300, 6, 3),
                                 servo(18, 300, 7, 3), servo(21, 50, 8, 0)});
    const link::ConfigureResponse sv = checkConfigure(s.board, servos, plan);
    CHECK(sv.results[7] == link::ConfigResult::Ok);
    CHECK(sv.results[8] == link::ConfigResult::OutOfRange);
    // A fifth frequency finds no LEDC timer.
    const auto freqs = request({servo(1, 50), servo(2, 100, 1, 1), servo(6, 200, 2, 2),
                                servo(7, 300, 3, 3), servo(8, 333, 4, 3)});
    const link::ConfigureResponse fq = checkConfigure(s.board, freqs, plan);
    CHECK(fq.results[3] == link::ConfigResult::Ok);
    CHECK(fq.results[4] == link::ConfigResult::FrequencyConflict);

    const auto too_fast = request({motor(1, 2, 200000)});
    CHECK(checkConfigure(s.board, too_fast, plan).results[0] == link::ConfigResult::OutOfRange);
    const auto servo_fast = request({servo(1, 400)});
    CHECK(checkConfigure(s.board, servo_fast, plan).results[0] == link::ConfigResult::OutOfRange);
    const auto bus_pin = request({motor(10, 2, 25000)});
    CHECK(checkConfigure(s.board, bus_pin, plan).results[0] == link::ConfigResult::PinConflict);
    const auto other_bus_pin = request({motor(4, 2, 25000)});
    CHECK(checkConfigure(s.board, other_bus_pin, plan).results[0] == link::ConfigResult::PinConflict);

    // The fifth encoder finds no PCNT unit.
    const auto encoders = request({encoder(1, 2), encoder(6, 7, 0, 1), encoder(8, 9, 0, 2),
                                   encoder(17, 18, 0, 3), encoder(21, 39, 0, 4)});
    const link::ConfigureResponse e = checkConfigure(s.board, encoders, plan);
    CHECK(e.results[3] == link::ConfigResult::Ok);
    CHECK(e.results[4] == link::ConfigResult::OutOfRange);
}

