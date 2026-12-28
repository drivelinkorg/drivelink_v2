#include "doctest.h"

#include <cstring>
#include <initializer_list>
#include <set>

#include "drivelink/hwcaps/checker.hpp"
#include "drivelink/hwcaps/registry.hpp"

using namespace drivelink::hwcaps;

namespace {

std::set<uint8_t> pinsAllowed(const Board &board, uint8_t closed_groups,
                              bool (*allowed)(const Board &, uint8_t, uint8_t))
{
    std::set<uint8_t> out;
    for (const PinDesc &p : board.mcu->pins) {
        if (allowed(board, p.code, closed_groups)) {
            out.insert(p.code);
        }
    }
    return out;
}

std::set<uint8_t> modulePins(const Board &board, uint8_t closed_groups = pin_group::kAll)
{
    return pinsAllowed(board, closed_groups, isModulePinAllowed);
}

std::set<uint8_t> linkPins(const Board &board, uint8_t closed_groups = pin_group::kAll)
{
    return pinsAllowed(board, closed_groups, isLinkPinAllowed);
}

std::set<uint8_t> range(uint8_t first, uint8_t last)
{
    std::set<uint8_t> out;
    for (unsigned c = first; c <= last; ++c) {
        out.insert(static_cast<uint8_t>(c));
    }
    return out;
}

} // namespace

TEST_CASE("hwcaps boards: every registry board has one table")
{
    CHECK(kAllBoards.size() == 6U);
    for (const Board *b : kAllBoards) {
        REQUIRE(b != nullptr);
        CHECK(findBoard(b->id) == b);
        CHECK(b->mcu != nullptr);
        CHECK(b->hash != 0U);
        CHECK(std::strlen(b->name) > 0U);
        for (size_t i = 1; i < b->overlays.size(); ++i) {
            CHECK(b->overlays[i - 1U].code < b->overlays[i].code);
        }
        for (const Board *other : kAllBoards) {
            if (other != b) {
                CHECK(other->hash != b->hash);
            }
        }
    }
    CHECK(findBoard(BoardId::Unknown) == nullptr);
}

TEST_CASE("hwcaps boards: the S3 devkit keeps the gpio_policy pin sets")
{
    // The sets core/gpio_policy.hpp held before M3b: GPIO 0-48 less 22-25,
    // reserved 19/20 (USB) and 26-37 (flash, PSRAM), UART0 43/44 link only.
    const Board &b = kBoardEsp32s3Devkit;
    CHECK(b.id == BoardId::Esp32s3Devkit);
    CHECK(b.mcu == &kMcuEsp32s3);
    CHECK(b.link_transport == LinkTransport::Uart);
    CHECK(b.link_tx_pin == 43U);
    CHECK(b.link_rx_pin == 44U);
    CHECK(isValidUartLink(b, 43U, 44U));
    CHECK(offersUartLink(b));
    CHECK(offersTransport(b, LinkTransport::Uart));
    CHECK_FALSE(offersTransport(b, LinkTransport::UsbCdc));

    std::set<uint8_t> link = range(0U, 48U);
    for (uint8_t c : std::initializer_list<uint8_t>{19U, 20U, 22U, 23U, 24U, 25U}) {
        link.erase(c);
    }
    for (uint8_t c = 26U; c <= 37U; ++c) {
        link.erase(c);
    }
    std::set<uint8_t> module = link;
    module.erase(43U);
    module.erase(44U);
    CHECK(linkPins(b) == link);
    CHECK(modulePins(b) == module);
    CHECK(module.size() == 29U);

    // Informational flags refuse nothing yet.
    CHECK((pinFlags(b, 0U) & pin_flag::kStrap) != 0U);
    CHECK(isModulePinAllowed(b, 0U));
    CHECK((pinFlags(b, 48U) & pin_flag::kBoardUsed) != 0U);
    CHECK(isModulePinAllowed(b, 48U));
    CHECK(std::strcmp(pinLabel(b, 19U), "USB_D-") == 0);
}

TEST_CASE("hwcaps boards: the S3 devkit opens GPIO33-37 with octal and GPIO26 with psram")
{
    const Board &b = kBoardEsp32s3Devkit;
    for (uint8_t c = 33U; c <= 37U; ++c) {
        CHECK(pinGroup(b, c) == pin_group::kOctal);
    }
    CHECK(pinGroup(b, 26U) == pin_group::kPsram);
    for (uint8_t c = 27U; c <= 32U; ++c) {
        CHECK(pinGroup(b, c) == pin_group::kNone); // flash: always reserved
        CHECK_FALSE(isModulePinAllowed(b, c, pin_group::kNone));
    }
    CHECK(pinGroup(b, 1U) == pin_group::kNone);
    CHECK(std::strcmp(pinLabel(b, 33U), "SPIIO4") == 0);

    // A closed group reads as reserved; an open one leaves the pin's own flags.
    CHECK((pinFlags(b, 33U) & pin_flag::kReserved) != 0U);
    CHECK((pinFlags(b, 33U, pin_group::kPsram) & pin_flag::kReserved) == 0U);
    CHECK((pinFlags(b, 26U, pin_group::kOctal) & pin_flag::kReserved) == 0U);

    const std::set<uint8_t> closed = modulePins(b);
    const std::set<uint8_t> octal = range(33U, 37U);
    std::set<uint8_t> expect = closed;
    expect.insert(octal.begin(), octal.end());
    CHECK(modulePins(b, pin_group::kPsram) == expect); // a quad-PSRAM board
    expect.insert(26U);
    CHECK(modulePins(b, pin_group::kNone) == expect); // a board without PSRAM
    CHECK(expect.size() == 35U);
    CHECK(modulePins(b, pin_group::kAll) == closed); // octal PSRAM, or a caller that doesn't know

    std::set<uint8_t> link = linkPins(b);
    CHECK(link.count(33U) == 0U);
    link.insert(octal.begin(), octal.end());
    link.insert(26U);
    CHECK(linkPins(b, pin_group::kNone) == link);
    CHECK_FALSE(isValidUartLink(b, 33U, 44U));
    CHECK(isValidUartLink(b, 33U, 44U, pin_group::kPsram));
}

TEST_CASE("hwcaps boards: only the main S3 devkit has pin groups")
{
    for (const Board *b : kAllBoards) {
        if (b == &kBoardEsp32s3Devkit) {
            continue;
        }
        for (const PinOverlay &ov : b->overlays) {
            CHECK(ov.group == pin_group::kNone);
        }
        // Opening every group changes nothing on them.
        CHECK(modulePins(*b, pin_group::kNone) == modulePins(*b));
    }
    // The aux S3 board files keep the PSRAM pins reserved.
    for (uint8_t c : std::initializer_list<uint8_t>{26U, 33U, 34U, 35U, 36U, 37U}) {
        CHECK_FALSE(isModulePinAllowed(kBoardEsp32s3AuxDevkitSpi, c, pin_group::kNone));
        CHECK_FALSE(isModulePinAllowed(kBoardEsp32s3AuxDevkitI2c, c, pin_group::kNone));
    }
}

TEST_CASE("hwcaps boards: the S3 aux devkits keep both buses, straps and enable out")
{
    const std::set<uint8_t> expected{0U, 1U, 2U, 3U, 6U, 7U, 8U, 9U, 17U, 18U, 21U, 39U, 40U, 41U, 42U, 45U, 46U, 47U};
    CHECK(modulePins(kBoardEsp32s3AuxDevkitSpi) == expected);
    CHECK(modulePins(kBoardEsp32s3AuxDevkitI2c) == expected);
    CHECK(kBoardEsp32s3AuxDevkitSpi.link_transport == LinkTransport::SpiSlave);
    CHECK(kBoardEsp32s3AuxDevkitI2c.link_transport == LinkTransport::I2cSlave);
    for (uint8_t c : std::initializer_list<uint8_t>{10U, 11U, 12U, 13U}) {
        CHECK((pinFlags(kBoardEsp32s3AuxDevkitSpi, c) & pin_flag::kLinkOnly) != 0U);
        CHECK_FALSE(isLinkPinAllowed(kBoardEsp32s3AuxDevkitI2c, c));
    }
    for (uint8_t c : std::initializer_list<uint8_t>{4U, 5U}) {
        CHECK((pinFlags(kBoardEsp32s3AuxDevkitI2c, c) & pin_flag::kLinkOnly) != 0U);
        CHECK_FALSE(isLinkPinAllowed(kBoardEsp32s3AuxDevkitSpi, c));
    }
    for (uint8_t c : std::initializer_list<uint8_t>{0U, 3U, 45U, 46U}) {
        CHECK((pinFlags(kBoardEsp32s3AuxDevkitSpi, c) & pin_flag::kUnsafeAtReset) != 0U);
    }
    CHECK_FALSE(offersUartLink(kBoardEsp32s3AuxDevkitSpi));
    CHECK_FALSE(offersTransport(kBoardEsp32s3AuxDevkitI2c, LinkTransport::Uart));
    CHECK(offersTransport(kBoardEsp32s3AuxDevkitI2c, LinkTransport::I2cSlave));
}

TEST_CASE("hwcaps boards: the F411 aux boards keep both buses, straps and enable out (aux_controller/D-14)")
{
    // Module pins: PA1-PA9, PA15 and PB4-PB9. PA15 (JTDI) and PB4 (NJTRST)
    // are pulled up at reset, so they stay module pins flagged unsafe.
    std::set<uint8_t> expected = range(stm32Pin('A', 1), stm32Pin('A', 9));
    expected.insert(stm32Pin('A', 15));
    const std::set<uint8_t> port_b = range(stm32Pin('B', 4), stm32Pin('B', 9));
    expected.insert(port_b.begin(), port_b.end());
    const std::set<uint8_t> spi{stm32Pin('B', 12), stm32Pin('B', 13), stm32Pin('B', 14), stm32Pin('B', 15)};
    const std::set<uint8_t> i2c{stm32Pin('B', 10), stm32Pin('B', 3)};
    const std::pair<char, uint8_t> reserved[] = {
        {'H', 0}, {'H', 1}, {'C', 14}, {'C', 15}, {'A', 11}, {'A', 12}, {'A', 13}, {'A', 14},
        {'C', 13}, {'A', 0}, {'B', 2}, {'A', 10}, {'B', 0}, {'B', 1},
    };
    struct Case {
        const Board *board;
        LinkTransport transport;
        const std::set<uint8_t> *link;
        const std::set<uint8_t> *other;
        PeripheralKind link_unit;
    };
    const Case cases[] = {
        {&kBoardWeactBlackpillF411AuxSpi, LinkTransport::SpiSlave, &spi, &i2c, PeripheralKind::Spi},
        {&kBoardWeactBlackpillF411AuxI2c, LinkTransport::I2cSlave, &i2c, &spi, PeripheralKind::I2c},
    };
    for (const Case &c : cases) {
        const Board &b = *c.board;
        CAPTURE(b.name);
        CHECK(findBoard(b.id) == &b);
        CHECK(b.mcu == &kMcuStm32f411ceux);
        CHECK(b.link_transport == c.transport);
        CHECK(offersTransport(b, c.transport));
        CHECK_FALSE(offersUartLink(b));
        CHECK(b.default_layout.empty());
        // Every pin the F411's table offers to modules is outside the
        // reserved pins and both buses.
        CHECK(modulePins(b) == expected);
        CHECK(linkPins(b).empty()); // no UART link to place
        for (uint8_t pin : *c.link) {
            CHECK((pinFlags(b, pin) & pin_flag::kLinkOnly) != 0U);
            CHECK_FALSE(isModulePinAllowed(b, pin));
        }
        CHECK(b.link_pins.size() == c.link->size());
        for (const LinkPin &entry : b.link_pins) {
            CHECK(c.link->contains(entry.pin));
            CHECK(linkPin(b, entry.fn) == entry.pin);
        }
        for (uint8_t pin : *c.other) {
            CHECK(pinFlags(b, pin) == pin_flag::kReserved);
        }
        for (const auto &[port, pin] : reserved) {
            CAPTURE(port);
            CAPTURE(pin);
            CHECK(pinFlags(b, stm32Pin(port, pin)) == pin_flag::kReserved);
        }
        CHECK((pinFlags(b, stm32Pin('A', 15)) & pin_flag::kUnsafeAtReset) != 0U);
        CHECK((pinFlags(b, stm32Pin('B', 4)) & pin_flag::kUnsafeAtReset) != 0U);
        bool timer5 = false;
        bool link_unit = false;
        for (const auto &r : b.reserved_units) {
            timer5 = timer5 || (r.peripheral == PeripheralKind::Timer && r.unit == 5U);
            link_unit = link_unit || (r.peripheral == c.link_unit && r.unit == 2U);
        }
        CHECK(timer5);
        CHECK(link_unit);
    }
}

TEST_CASE("hwcaps boards: WeAct MiniSTM32H723 overlay")
{
    const Board &b = kBoardWeactMiniStm32h723;
    CHECK(b.mcu == &kMcuStm32h723vgtx);
    CHECK(b.link_transport == LinkTransport::UsbCdc);
    // The UART option (multi_controller/D-169, multi_controller/D-171): USART3 on PD8/PD9, still module pins.
    CHECK(b.link_tx_pin == stm32Pin('D', 8));
    CHECK(b.link_rx_pin == stm32Pin('D', 9));
    CHECK(offersUartLink(b));
    CHECK(offersTransport(b, LinkTransport::UsbCdc));
    CHECK(offersTransport(b, LinkTransport::Uart));
    CHECK_FALSE(offersTransport(b, LinkTransport::None));
    CHECK(isModulePinAllowed(b, stm32Pin('D', 8)));
    CHECK(isLinkPinAllowed(b, stm32Pin('D', 8)));
    CHECK(isValidUartLink(b, stm32Pin('D', 8), stm32Pin('D', 9)));
    CHECK(isValidUartLink(b, stm32Pin('B', 10), stm32Pin('B', 11))); // USART3 elsewhere
    CHECK_FALSE(isValidUartLink(b, stm32Pin('D', 8), stm32Pin('A', 10))); // USART3 TX, USART1 RX
    CHECK_FALSE(isValidUartLink(b, stm32Pin('D', 9), stm32Pin('D', 8)));  // swapped
    CHECK(b.led_pin == stm32Pin('E', 3));
    CHECK(b.led_active_high);
    REQUIRE(b.external_flash.size() == 2U);
    CHECK(b.external_flash[0].bus == PeripheralKind::Octospi);
    CHECK(b.external_flash[0].size_kb == 8192U);
    CHECK(b.external_flash[1].bus == PeripheralKind::Spi);
    CHECK(b.external_flash[1].unit == 1U);

    const std::pair<char, uint8_t> reserved[] = {
        {'H', 0}, {'H', 1}, {'C', 14}, {'C', 15}, {'A', 13}, {'A', 14}, {'A', 11}, {'A', 12},
        {'B', 3}, {'B', 4}, {'D', 6}, {'D', 7}, {'B', 2}, {'B', 6}, {'D', 11}, {'D', 12},
        {'D', 13}, {'E', 2}, {'E', 3}, {'C', 13},
    };
    for (const auto &[port, pin] : reserved) {
        CAPTURE(port);
        CAPTURE(pin);
        CHECK_FALSE(isLinkPinAllowed(b, stm32Pin(port, pin)));
    }
    CHECK(modulePins(b).size() == 82U - 20U);

    CHECK((pinFlags(b, stm32Pin('A', 15)) & pin_flag::kUnsafeAtReset) != 0U);
    CHECK(isModulePinAllowed(b, stm32Pin('A', 15)));
    for (uint8_t pin = 10U; pin <= 14U; ++pin) {
        CHECK((pinFlags(b, stm32Pin('E', pin)) & pin_flag::kBoardUsed) != 0U);
        CHECK(isModulePinAllowed(b, stm32Pin('E', pin)));
    }
    CHECK(std::strcmp(pinLabel(b, stm32Pin('B', 9)), "CAM_SDA") == 0);
}

TEST_CASE("hwcaps boards: main boards carry their default layout (multi_controller/D-89)")
{
    // Loop params by protocol item id: rate_hz 1, realtime 2, core 3, priority 4.
    const auto param = [](const DefaultInstance &e, uint16_t id) -> uint32_t {
        for (const DefaultParam &p : e.params) {
            if (p.id == id) {
                return p.value;
            }
        }
        FAIL("param " << id << " missing");
        return 0;
    };
    for (const Board *b : {&kBoardEsp32s3Devkit, &kBoardWeactMiniStm32h723}) {
        CAPTURE(b->name);
        REQUIRE(b->default_layout.size() == 2U);
        const DefaultInstance &control = b->default_layout[0];
        const DefaultInstance &sensor = b->default_layout[1];
        CHECK(control.instance == 0U);
        CHECK(control.loop == kNoLoop);
        CHECK(std::strcmp(control.label, "control") == 0);
        CHECK(param(control, 1) == 1000U);
        CHECK(param(control, 2) == 1U);
        CHECK(param(control, 3) == (b->mcu->cores > 1U ? 1U : 0U));
        CHECK(param(control, 4) == 20U);
        CHECK(sensor.instance == 1U);
        CHECK(std::strcmp(sensor.label, "sensor") == 0);
        CHECK(param(sensor, 2) == 0U);
        CHECK(param(sensor, 3) == 0U);
    }
    CHECK(kBoardEsp32s3AuxDevkitSpi.default_layout.empty());
    CHECK(kBoardEsp32s3AuxDevkitI2c.default_layout.empty());
}
