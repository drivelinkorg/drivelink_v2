// The STM32's joining code, from the interfaces of the modules down to the
// registers: bus_master (I2cMaster, SpiMaster, Boot0) and the module adapters
// (motor PWM, encoder, servo, reset line) on the real drivers, the H723's real pin
// table and the register model with its hardware rules (tests/stm32_h7_model).
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "bus_master/gpio.hpp"
#include "bus_master/i2c.hpp"
#include "bus_master/spi.hpp"
#include "core_os/clock.hpp"
#include "drivelink/hwcaps/registry.hpp"
#include "drivelink/protocol/aux_link/transfer.hpp"
#include "drivelink/protocol/defs.hpp"
#include "i2c_bus.hpp"
#include "mod_aux_link/reset_line.hpp"
#include "mod_motor/hardware.hpp"
#include "mod_servo/hardware.hpp"
#include "spi_loop.hpp"
#include "stm32_module_adapters/adapters.hpp"
#include "stm32_spi/spi_regs.hpp"
#include "stm32_tim/timer.hpp"
#include "stm32h7xx.h"

namespace {

using h7_model::chip;
namespace hc = drivelink::hwcaps;

// -- the units on the model ---------------------------------------------------
// The drivers' own H723 tables hold bus addresses as constants, so the test needs
// its own. The real ones are checked against ST's header when the firmware is built.

template <typename Reg>
uintptr_t at(Reg &reg)
{
    return reinterpret_cast<uintptr_t>(&reg);
}

stm32_spi::DmaLink dmaLink(uint8_t stream, uint8_t request, int16_t irq)
{
    return {at(chip.stream[stream]), at(chip.dmamux[stream]), stream, request, irq};
}

stm32_tim::UnitInfo timer(uint8_t unit, bool counter32)
{
    const bool tim1 = unit == 1U;
    return {.unit = unit,
            .base = at(chip.tim[unit - 1U]),
            .bus = tim1 ? stm32_tim::Bus::Apb2 : stm32_tim::Bus::Apb1,
            .enable_bit = static_cast<uint8_t>(tim1 ? 0U : unit - 2U),
            .rcc_enable = at(tim1 ? chip.rcc.APB2ENR : chip.rcc.APB1LENR),
            .rcc_reset = at(tim1 ? chip.rcc.APB2RSTR : chip.rcc.APB1LRSTR),
            .channels = 4,
            .counter32 = counter32,
            .main_output = tim1,
            .encoder = true};
}

// -- the board ------------------------------------------------------------------

constexpr uint8_t code(char port, uint8_t pin) { return static_cast<uint8_t>(((port - 'A') << 4) | pin); }

/// What a pin's registers say.
struct PinState {
    uint32_t mode; ///< 0 input, 1 output, 2 alternate, 3 analog
    uint32_t af;
    bool open_drain;
    uint32_t pull;
    bool latch;
    bool operator==(const PinState &) const = default;
};

PinState state(uint8_t pin_code)
{
    const GPIO_TypeDef &gpio = chip.gpio[pin_code >> 4U];
    const unsigned pin = pin_code & 0xFU;
    return {(gpio.MODER >> (2U * pin)) & 3U, (gpio.AFR[pin / 8U] >> (4U * (pin % 8U))) & 0xFU,
            ((gpio.OTYPER >> pin) & 1U) != 0U, (gpio.PUPDR >> (2U * pin)) & 3U, ((gpio.ODR >> pin) & 1U) != 0U};
}

bool analog(uint8_t pin_code) { return state(pin_code).mode == 3U; }

/// An output with that level, as the pin's push-pull or open-drain driver gives it.
bool output(uint8_t pin_code, bool high)
{
    return state(pin_code).mode == 1U && state(pin_code).latch == high;
}

/// An alternate function of a push-pull pin without a pull.
bool pushPull(uint8_t pin_code, uint32_t af) { return state(pin_code) == PinState{2, af, false, 0, state(pin_code).latch}; }

constexpr uint8_t kScl = code('B', 8);
constexpr uint8_t kSda = code('B', 9);

struct PinWrite {
    uint8_t pin;
    bool level;
    uint32_t tim1_compare; ///< TIM1's CCR1 at that moment
};

int64_t now_us = 0;

/// The I2C bus, with the lines of kScl and kSda as a slave may hold them, and a log of pin writes.
struct Board : i2c_bus::BusLink {
    std::vector<PinWrite> writes;
    unsigned sda_held_for = 0; ///< SCL pulses until the slave lets SDA go
    bool scl_held = false;
    unsigned scl_rises = 0;
    unsigned stops = 0; ///< SDA rising while SCL is high

    void i2cCr2(I2C_TypeDef &i2c, uint32_t value) override
    {
        now_us += 100; // the transfer takes time
        BusLink::i2cCr2(i2c, value);
    }

    void pin(uint8_t pin_code, bool level) override
    {
        writes.push_back({pin_code, level, chip.tim[0].CCR1});
        if (pin_code != kScl && pin_code != kSda) { return; }
        const bool scl = high(kScl);
        const bool sda = high(kSda);
        settle();
        if (!scl && high(kScl)) {
            ++scl_rises;
            if (sda_held_for != 0U && --sda_held_for == 0U) { settle(); }
        } else if (scl && !sda && high(kSda)) {
            ++stops;
        }
    }

    static bool high(uint8_t pin_code) { return ((chip.gpio[pin_code >> 4U].IDR >> (pin_code & 0xFU)) & 1U) != 0U; }

    /// Open-drain lines with pull-ups: low if anyone pulls.
    void settle() const
    {
        h7_model::drive(kScl, !scl_held && !pulledLow(kScl));
        h7_model::drive(kSda, sda_held_for == 0U && !pulledLow(kSda));
    }

private:
    static bool pulledLow(uint8_t pin_code) { return output(pin_code, false); }
};

/// The buffers that the SPI driver was given, each checked by it to be in the DMA region.
std::vector<std::span<uint8_t>> dma_buffers;
bool dma_region_ok = true;

uint8_t *bufferAt(uint32_t low32)
{
    for (const auto buffer : dma_buffers) {
        if (static_cast<uint32_t>(at(buffer.front())) == low32) { return buffer.data(); }
    }
    return nullptr;
}

// The kernel clocks differ, so that a unit on the wrong one shows.
constexpr uint32_t kI2c123Hz = 120'000'000;
constexpr uint32_t kI2c4Hz = 100'000'000;
constexpr uint32_t kSpi123Hz = 80'000'000;
constexpr uint32_t kSpi45Hz = 64'000'000;

struct Fresh {
    Board board;
    h7_model::Session session{&board};
    Fresh()
    {
        stm32_module_adapters::setMcu(hc::kMcuStm32h723vgtx);
        stm32_i2c::setClocks(kI2c123Hz, kI2c4Hz);
        stm32_spi::setClocks(kSpi123Hz, kSpi45Hz);
        stm32_tim::setClocks(h7_model::kTimerHz, h7_model::kTimerHz);
        dma_buffers.clear();
        dma_region_ok = true;
        board.settle();
    }
};

constexpr int32_t kNoMem = -12;
constexpr int32_t kBusy = -16;
constexpr int32_t kInvalid = -22;
constexpr int32_t kTimeout = -110;

} // namespace

std::span<const stm32_i2c::UnitInfo> stm32_i2c::units() noexcept
{
    static const std::array<UnitInfo, 2> table{{{1, at(chip.i2c[0]), Bus::Apb1, 21, 31, 32},
                                                {4, at(chip.i2c[3]), Bus::Apb4, 7, 95, 96}}};
    return table;
}

std::span<const stm32_spi::UnitInfo> stm32_spi::units() noexcept
{
    static const std::array<UnitInfo, 3> table{{
        {2, at(chip.spi[1]), Bus::Apb1, 14, KernelClock::Spi123, 36, at(chip.dma[0]), 1, dmaLink(2, 39, 13),
         dmaLink(3, 40, 14)},
        {3, at(chip.spi[2]), Bus::Apb1, 15, KernelClock::Spi123, 51, at(chip.dma[0]), 1, dmaLink(4, 61, 15),
         dmaLink(5, 62, 16)},
        {4, at(chip.spi[3]), Bus::Apb2, 13, KernelClock::Spi45, 84, at(chip.dma[0]), 1, dmaLink(6, 83, 17),
         dmaLink(7, 84, 47)},
    }};
    return table;
}

std::span<const stm32_tim::UnitInfo> stm32_tim::units() noexcept
{
    static const std::array<UnitInfo, 3> table{{timer(1, false), timer(2, true), timer(3, false)}};
    return table;
}

int64_t core_os::nowUs() { return ++now_us; }
int64_t stm32_spi::os::nowUs() noexcept { return ++now_us; }
void stm32_spi::os::waitSckPeriod(uint32_t) noexcept {}
void stm32_spi::os::sleepTick() noexcept { now_us += 1'000; }

bool stm32_spi::os::inDmaRegion(const void *p, size_t len) noexcept
{
    if (dma_region_ok) { dma_buffers.emplace_back(static_cast<uint8_t *>(const_cast<void *>(p)), len); }
    return dma_region_ok;
}

// -- I2C ------------------------------------------------------------------------

namespace {

/// An I2C unit on kSda and kScl with a device at the slave's address.
struct OpenI2c {
    Fresh fresh;
    bus_master::I2cMaster master;
    bus_master::I2cMaster::Device device;
    explicit OpenI2c(uint8_t unit = 1)
    {
        i2c_bus::connect(chip.i2c[unit - 1U], unit);
        REQUIRE(master.open(unit, kSda, kScl) == core_os::kOk);
        REQUIRE(master.add(device, i2c_bus::bus.slave_address, 400'000) == core_os::kOk);
    }
    ~OpenI2c() { (void)master.remove(device); }
};

} // namespace

TEST_CASE("stm32 joining: an I2C master's pins get the unit's own alternate function, open-drain with pull-ups")
{
    Fresh fresh;
    for (const auto &[unit, af] : {std::pair<uint8_t, uint32_t>{1, 4}, {4, 6}}) { // the same pins serve both
        CAPTURE(unit);
        bus_master::I2cMaster master;
        REQUIRE(master.open(unit, kSda, kScl) == core_os::kOk);
        for (const uint8_t pin : {kSda, kScl}) {
            CHECK(state(pin).mode == 2U);
            CHECK(state(pin).af == af);
            CHECK(state(pin).open_drain);
            CHECK(state(pin).pull == 1U);
        }
        CHECK((chip.i2c[unit - 1U].CR1.value & 1U) != 0U);
        CHECK(master.open(unit, kSda, kScl) == kBusy);
    }
    CHECK(analog(kSda)); // its owner is gone
    CHECK(analog(kScl));
}

TEST_CASE("stm32 joining: an I2C master refuses pins and units that don't belong together")
{
    Fresh fresh;
    bus_master::I2cMaster master;
    CHECK(master.open(1, kScl, kSda) == kInvalid); // swapped
    CHECK(master.open(1, kSda, kSda) == kInvalid);
    CHECK(master.open(2, kSda, kScl) == kInvalid); // I2C2 isn't on these
    CHECK(master.open(1, code('A', 0), kScl) == kInvalid);
    CHECK(master.open(9, kSda, kScl) == kInvalid);
    CHECK(analog(kSda));
    CHECK(analog(kScl));

    bus_master::I2cMaster first;
    REQUIRE(first.open(1, kSda, kScl) == core_os::kOk);
    CHECK(master.open(1, code('B', 7), code('B', 6)) == kBusy); // the unit has an owner
    CHECK(analog(code('B', 7)));
}

TEST_CASE("stm32 joining: an I2C transfer writes, reads after a repeated START, and uses the device's own timing")
{
    OpenI2c bus;
    i2c_bus::bus.to_send = {0xA0, 0xFB};
    const std::array<uint8_t, 1> reg{0x1A};
    std::array<uint8_t, 2> in{};
    int64_t called_at = 0;
    const int64_t before = now_us;
    bus_master::I2cDriverCounts counts{9, 9};
    REQUIRE(bus.master.transfer(bus.device, reg, in, 10, &called_at, &counts) == core_os::kOk);
    CHECK(i2c_bus::bus.violation.empty());
    CHECK(i2c_bus::bus.received == std::vector<uint8_t>{0x1A});
    CHECK(in == std::array<uint8_t, 2>{0xA0, 0xFB});
    CHECK(i2c_bus::bus.starts.size() == 2U);
    CHECK(called_at == before + 1); // the first look at the clock
    CHECK(now_us > called_at);
    CHECK(counts.bus_errors == 0U);
    CHECK(counts.unit_resets == 0U);
    // 120 MHz / 4: SCL low 1,633 ns and high 767 ns, with two synchronizations of 67 ns 395 kHz.
    CHECK(chip.i2c[0].TIMINGR.value == 0x30C7'1630U);

    bus_master::I2cMaster::Device slow;
    REQUIRE(bus.master.add(slow, i2c_bus::bus.slave_address, 100'000) == core_os::kOk);
    CHECK(bus.master.transfer(slow, reg, {}, 10) == core_os::kOk);
    CHECK(chip.i2c[0].TIMINGR.value == 0x90F3'363FU); // 5,333 ns and 4,583 ns: 99.5 kHz
    CHECK(bus.master.remove(slow) == core_os::kOk);
    CHECK(bus.master.transfer(slow, reg, {}, 10) == kInvalid);
    CHECK(bus.master.add(slow, 0x80, 100'000) == kInvalid);
    CHECK_FALSE(slow.ready());
}

TEST_CASE("stm32 joining: I2C4 has its timing from its own clock")
{
    OpenI2c bus{4};
    const std::array<uint8_t, 1> out{1};
    CHECK(bus.master.transfer(bus.device, out, {}, 10) == core_os::kOk);
    CHECK(chip.i2c[3].TIMINGR.value == 0x20D8'1835U); // 100 MHz / 3: 1,620 ns and 750 ns, 398 kHz
}

TEST_CASE("stm32 joining: a failed I2C transfer says why, with the driver's counts of that transfer")
{
    OpenI2c bus;
    const std::array<uint8_t, 2> out{1, 2};
    bus_master::I2cDriverCounts counts;

    bus_master::I2cMaster::Device absent;
    REQUIRE(bus.master.add(absent, 0x55, 400'000) == core_os::kOk);
    const auto nack = bus.master.transfer(absent, out, {}, 10, nullptr, &counts);
    CHECK(bus_master::i2cFailure(nack) == bus_master::I2cFailure::Aborted);
    CHECK(counts.unit_resets == 0U);
    CHECK(bus.master.remove(absent) == core_os::kOk);

    i2c_bus::connect(chip.i2c[0], 1);
    i2c_bus::bus.berr_at = 0;
    CHECK(bus.master.transfer(bus.device, out, {}, 10, nullptr, &counts) == core_os::kOk);
    CHECK(counts.bus_errors == 1U);

    i2c_bus::connect(chip.i2c[0], 1);
    i2c_bus::bus.stall_at = 1;
    const auto stalled = bus.master.transfer(bus.device, out, {}, 10, nullptr, &counts);
    CHECK(bus_master::i2cFailure(stalled) == bus_master::I2cFailure::Timeout);
    CHECK(counts.unit_resets == 1U);
    CHECK(counts.bus_errors == 0U); // the one before isn't counted again
    i2c_bus::connect(chip.i2c[0], 1);
    CHECK(bus.master.transfer(bus.device, out, {}, 10, nullptr, &counts) == core_os::kOk);
    CHECK(counts.unit_resets == 0U);

    CHECK(bus_master::i2cFailure(kBusy) == bus_master::I2cFailure::Driver);
}

TEST_CASE("stm32 joining: clocking frees an SDA line that a slave holds, and ends with a STOP")
{
    OpenI2c bus;
    Board &board = bus.fresh.board;
    board.sda_held_for = 5;
    board.settle();
    CHECK(bus.master.lowLines() == bus_master::kSdaLow);
    CHECK(bus.master.clearLines().error == kBusy); // the unit still drives the pins
    CHECK(board.scl_rises == 0U);

    REQUIRE(bus.master.close() == core_os::kOk);
    const auto result = bus.master.clearLines();
    CHECK(result.error == core_os::kOk);
    CHECK(result.low == 0U);
    CHECK(board.scl_rises == 5U + 1U); // the slave's pulses and the STOP's
    CHECK(board.stops == 1U);
    CHECK(state(kSda) == PinState{1, state(kSda).af, true, 1, true});
    CHECK(state(kScl) == PinState{1, state(kScl).af, true, 1, true});

    // The same master opens again and works.
    REQUIRE(bus.master.open(1, kSda, kScl) == core_os::kOk);
    const std::array<uint8_t, 1> out{3};
    CHECK(bus.master.transfer(bus.device, out, {}, 10) == core_os::kOk);
}

TEST_CASE("stm32 joining: lines that stay low are reported after nine clocks, or at once for SCL")
{
    OpenI2c bus;
    Board &board = bus.fresh.board;
    REQUIRE(bus.master.close() == core_os::kOk);
    board.sda_held_for = 100;
    board.settle();
    auto result = bus.master.clearLines();
    CHECK(result.error == kTimeout);
    CHECK(result.low == bus_master::kSdaLow);
    CHECK(board.scl_rises == 9U);
    CHECK(board.stops == 0U);

    board.sda_held_for = 0;
    board.scl_held = true;
    board.scl_rises = 0;
    board.settle();
    result = bus.master.clearLines();
    CHECK(result.error == kTimeout);
    CHECK(result.low == bus_master::kSclLow);
    CHECK(board.scl_rises == 0U);
}

// -- SPI ------------------------------------------------------------------------

namespace {

struct SpiPins {
    uint8_t unit;
    std::array<uint8_t, 3> pins; ///< SCLK, MOSI, MISO
    std::array<uint8_t, 3> af;
};
constexpr SpiPins kSpi2{2, {code('B', 13), code('B', 15), code('B', 14)}, {5, 5, 5}};
constexpr SpiPins kSpi3{3, {code('B', 3), code('B', 5), code('B', 4)}, {6, 7, 6}}; // MOSI has another one
constexpr SpiPins kSpi4{4, {code('E', 12), code('E', 14), code('E', 13)}, {5, 5, 5}};
constexpr uint8_t kCs = code('D', 8);

core_os::Err open(bus_master::SpiMaster &master, const SpiPins &on, uint32_t hz = 10'000'000)
{
    return master.open(on.unit, on.pins[0], on.pins[1], on.pins[2], bus_master::SpiMaster::kSlots, hz);
}

/// SPI2 with slot 0 on kCs and `length` bytes in the hardware.
struct Sending {
    Fresh fresh;
    bus_master::SpiMaster master;
    explicit Sending(size_t length)
    {
        REQUIRE(open(master, kSpi2) == core_os::kOk);
        REQUIRE(master.add(0, kCs, 0) == core_os::kOk);
        core_os::Err err = core_os::kOk;
        REQUIRE(master.queue(0, std::vector<uint8_t>(length, 1), err));
    }
};

} // namespace

TEST_CASE("stm32 joining: an SPI master gives each pin its own alternate function and lets them go")
{
    Fresh fresh;
    for (const SpiPins &on : {kSpi2, kSpi3, kSpi4}) {
        CAPTURE(on.unit);
        bus_master::SpiMaster master;
        REQUIRE(open(master, on, 15'000'000) == core_os::kOk);
        // Its own kernel clock by a power of two, never faster than asked.
        CHECK(master.actualHz() == (on.unit == 4U ? 8'000'000U : 10'000'000U));
        for (size_t i = 0; i < on.pins.size(); ++i) {
            const uint8_t pin = on.pins[i];
            CHECK(pushPull(pin, on.af[i]));
            CHECK(((chip.gpio[pin >> 4U].OSPEEDR >> (2U * (pin & 0xFU))) & 3U) == 1U); // medium
        }
        CHECK(open(master, on) == kBusy);
        CHECK(master.close() == 0U);
        CHECK(master.actualHz() == 0U);
        CHECK(std::all_of(on.pins.begin(), on.pins.end(), analog));
    }
}

TEST_CASE("stm32 joining: an SPI master refuses units and pins that don't belong together")
{
    Fresh fresh;
    bus_master::SpiMaster master;
    SpiPins wrong = kSpi2;
    std::swap(wrong.pins[1], wrong.pins[2]); // MOSI and MISO
    CHECK(open(master, wrong) == kInvalid);
    wrong = kSpi2;
    wrong.unit = 3;
    CHECK(open(master, wrong) == kInvalid);
    wrong.unit = 6; // on another DMA: no entry in the table
    CHECK(open(master, wrong) == kInvalid);
    CHECK(master.open(2, kSpi2.pins[0], kSpi2.pins[1], kSpi2.pins[2], 5, 1'000'000) == kInvalid);
    CHECK(std::all_of(kSpi2.pins.begin(), kSpi2.pins.end(), analog));

    REQUIRE(open(master, kSpi2) == core_os::kOk);
    bus_master::SpiMaster other;
    CHECK(open(other, kSpi2) == kBusy); // the unit has an owner, and no buffers are lost to the attempt
    CHECK(open(other, kSpi3) == core_os::kOk);
}

TEST_CASE("stm32 joining: two SPI masters share the DMA buffers, a third gets none until one closes")
{
    Fresh fresh;
    bus_master::SpiMaster first;
    bus_master::SpiMaster second;
    bus_master::SpiMaster third;
    REQUIRE(open(first, kSpi2) == core_os::kOk);
    REQUIRE(open(second, kSpi3) == core_os::kOk);
    CHECK(open(third, kSpi4) == kNoMem);
    CHECK(std::all_of(kSpi4.pins.begin(), kSpi4.pins.end(), analog));

    for (uint8_t slot = 0; slot < bus_master::SpiMaster::kSlots; ++slot) {
        REQUIRE(first.add(slot, static_cast<uint8_t>(kCs + slot), 0) == core_os::kOk);
        REQUIRE(second.add(slot, static_cast<uint8_t>(code('C', 0) + slot), 0) == core_os::kOk);
    }
    // Whole cache lines, none shared: the driver cleans and invalidates them by address.
    REQUIRE(dma_buffers.size() == 16U);
    std::sort(dma_buffers.begin(), dma_buffers.end(), [](auto a, auto b) { return a.data() < b.data(); });
    for (size_t i = 0; i < dma_buffers.size(); ++i) {
        CHECK(at(dma_buffers[i].front()) % 32U == 0U);
        CHECK(dma_buffers[i].size() % 32U == 0U);
        CHECK(dma_buffers[i].size() >= drivelink::protocol::aux_link::kMaxTransferBytes);
        if (i > 0U) { CHECK(dma_buffers[i - 1U].data() + dma_buffers[i - 1U].size() <= dma_buffers[i].data()); }
    }

    CHECK(second.close() == 0U);
    CHECK(open(third, kSpi4) == core_os::kOk);
}

TEST_CASE("stm32 joining: an SPI slot needs a pin of its own, a valid mode and DMA memory")
{
    Fresh fresh;
    bus_master::SpiMaster master;
    CHECK(master.add(0, kCs, 0) == kInvalid); // not open
    REQUIRE(open(master, kSpi2) == core_os::kOk);
    CHECK(master.add(4, kCs, 0) == kInvalid);
    CHECK(master.add(0, 0xFE, 0) == kInvalid);
    CHECK(master.add(0, kCs, 4) == kInvalid);
    dma_region_ok = false;
    CHECK(master.add(0, kCs, 0) == kInvalid);
    dma_region_ok = true;
    // None of these took the slot.
    CHECK(master.add(0, kCs, 0) == core_os::kOk);
    CHECK(output(kCs, true)); // not selected
    CHECK(master.add(0, kCs + 1, 0) == kInvalid);
    CHECK(master.add(1, kCs, 0) == kBusy);
    CHECK(master.add(1, kCs + 1, 0) == core_os::kOk);
}

TEST_CASE("stm32 joining: an SPI exchange sends the bytes and gives the reply with its start time")
{
    Fresh fresh;
    bus_master::SpiMaster master;
    REQUIRE(open(master, kSpi2) == core_os::kOk);
    REQUIRE(master.add(1, kCs, 1) == core_os::kOk);
    core_os::Err err = core_os::kOk;
    CHECK_FALSE(master.queue(0, std::array<uint8_t, 1>{1}, err)); // no such slot
    CHECK(err == kInvalid);
    CHECK_FALSE(master.queue(1, {}, err));
    CHECK(err == kInvalid);
    const std::vector<uint8_t> too_long(dma_buffers.front().size() + 1U);
    CHECK_FALSE(master.queue(1, too_long, err));
    CHECK(err == kInvalid);
    CHECK(master.poll(0).error == kInvalid);

    const std::array<uint8_t, 5> out{10, 20, 30, 40, 50};
    const int64_t before = now_us;
    REQUIRE(master.queue(1, out, err));
    CHECK(err == core_os::kOk);
    CHECK(output(kCs, false));
    CHECK(master.poll(1).pending);
    CHECK_FALSE(master.queue(1, out, err)); // its buffers are the DMA's: no error, try later
    CHECK(err == core_os::kOk);

    h7_model::loopBack(2, 2, 3, bufferAt, 1);
    CHECK(output(kCs, true));
    const auto done = master.poll(1);
    CHECK_FALSE(done.pending);
    CHECK(done.error == core_os::kOk);
    CHECK(std::vector<uint8_t>(done.rx.begin(), done.rx.end()) == std::vector<uint8_t>{11, 21, 31, 41, 51});
    REQUIRE(done.start_us.has_value());
    CHECK(*done.start_us > before);
    CHECK(*done.start_us <= now_us);
}

TEST_CASE("stm32 joining: an SPI transfer runs at its device's limit")
{
    Fresh fresh;
    bus_master::SpiMaster master;
    REQUIRE(open(master, kSpi2) == core_os::kOk);
    REQUIRE(master.add(0, kCs, 0) == core_os::kOk);
    const auto divider = [&](uint32_t max_hz) {
        core_os::Err err = core_os::kOk;
        REQUIRE(master.queue(0, std::array<uint8_t, 1>{1}, err, max_hz));
        h7_model::loopBack(2, 2, 3, bufferAt, 0);
        REQUIRE(master.poll(0).error == core_os::kOk);
        return 2U << (chip.spi[1].CFG1.value >> 28U); // MBR
    };
    CHECK(divider(0) == 8U); // the bus's own 10 MHz
    CHECK(divider(5'000'000) == 16U);
    CHECK(divider(20'000'000) == 8U); // no faster than the bus
}

TEST_CASE("stm32 joining: an SPI transfer's DMA error reaches the caller and is counted after the close")
{
    Sending sending(4);
    bus_master::SpiMaster &master = sending.master;
    chip.dma[0].LISR = 1U << 19U; // TEIF2, the RX stream
    stm32_spi::dmaIrq(1, 2);
    const auto done = master.poll(0);
    CHECK_FALSE(done.pending);
    CHECK(done.error == -5);
    CHECK(done.rx.empty());
    CHECK_FALSE(done.start_us.has_value());
    CHECK(master.dmaErrors() == 1U);
    CHECK(master.close() == 0U);
    CHECK(master.dmaErrors() == 1U);
}

// -- plain pins -----------------------------------------------------------------

TEST_CASE("stm32 joining: BOOT0 is low from the start, follows set(), and ends high-Z")
{
    Fresh fresh;
    {
        bus_master::Boot0 none;
        CHECK(none.open(drivelink::protocol::defs::kNoGpio) == core_os::kOk);
        CHECK(none.set(true) == core_os::kOk);
        CHECK(fresh.board.writes.empty());
        CHECK(none.open(0xFE) == kInvalid);

        bus_master::Boot0 boot0;
        REQUIRE(boot0.open(kCs) == core_os::kOk);
        CHECK(output(kCs, false));
        CHECK(boot0.set(true) == core_os::kOk);
        CHECK(output(kCs, true));
        CHECK(boot0.set(false) == core_os::kOk);
        CHECK(output(kCs, false));
    }
    CHECK(analog(kCs));
}

TEST_CASE("stm32 joining: a reset line never goes low by itself")
{
    Fresh fresh;
    core_os::Err err = core_os::kOk;
    CHECK(mod_aux_link::hw::openResetLine(0xFE, err) == nullptr);
    CHECK(err == kInvalid);

    auto line = mod_aux_link::hw::openResetLine(kCs, err);
    REQUIRE(line != nullptr);
    CHECK(err == core_os::kOk);
    CHECK(output(kCs, true));
    CHECK(state(kCs).open_drain);
    CHECK(state(kCs).pull == 0U); // the aux has its own
    CHECK(line->hold(true) == core_os::kOk);
    CHECK(output(kCs, false));
    line.reset(); // the owner goes while it holds the aux in reset
    CHECK(analog(kCs));
    std::vector<bool> levels;
    for (const PinWrite &write : fresh.board.writes) {
        if (write.pin == kCs) { levels.push_back(write.level); }
    }
    CHECK(levels == std::vector<bool>{true, false, true});
}

// -- motor and servo ------------------------------------------------------------

namespace {

constexpr uint8_t kPwm = code('E', 9);   // TIM1 CH1
constexpr uint8_t kPwm2 = code('E', 11); // TIM1 CH2
constexpr uint8_t kDir = code('E', 10);
constexpr uint8_t kDir2 = code('E', 8);

/// OCxM of a channel of TIM1: 4 is "force inactive", 6 PWM mode 1.
uint32_t outputMode(const TIM_TypeDef &tim, unsigned channel)
{
    const uint32_t ccmr = channel <= 2U ? tim.CCMR1 : tim.CCMR2;
    return (ccmr >> (4U + 8U * ((channel - 1U) % 2U))) & 7U;
}

} // namespace

TEST_CASE("stm32 joining: a motor output sets DIR before the compare, and keeps it at zero")
{
    Fresh fresh;
    core_os::Err err = core_os::kOk;
    auto motor = mod_motor::hw::openPwmDir(1, kPwm, kDir, 20'000, err);
    REQUIRE(motor != nullptr);
    const TIM_TypeDef &tim1 = chip.tim[0];
    CHECK(pushPull(kPwm, 1));
    CHECK(output(kDir, false));
    CHECK(tim1.ARR.value + 1U == 12'000U);
    CHECK(outputMode(tim1, 1) == 4U); // opened forced low

    CHECK(motor->releaseForce() == core_os::kOk);
    CHECK(outputMode(tim1, 1) == 6U);
    CHECK(motor->write(0.25F) == core_os::kOk);
    CHECK(tim1.CCR1 == 3'000U);
    fresh.board.writes.clear();
    CHECK(motor->write(-0.5F) == core_os::kOk);
    CHECK(tim1.CCR1 == 6'000U);
    REQUIRE(fresh.board.writes.size() == 1U);
    CHECK(fresh.board.writes[0].pin == kDir);
    CHECK(fresh.board.writes[0].level);
    CHECK(fresh.board.writes[0].tim1_compare == 3'000U); // still the old one
    CHECK(motor->write(0.F) == core_os::kOk);
    CHECK(tim1.CCR1 == 0U);
    CHECK(output(kDir, true));
    CHECK(motor->write(2.F) == core_os::kOk); // never above 100 %
    CHECK(tim1.CCR1 == 12'000U);
    CHECK(output(kDir, false));

    CHECK(motor->forceLow() == core_os::kOk);
    CHECK(outputMode(tim1, 1) == 4U);
    CHECK(motor->write(0.5F) == core_os::kOk);
    CHECK(outputMode(tim1, 1) == 4U); // a duty doesn't end the force
    motor.reset();
    CHECK(analog(kPwm));
    CHECK(state(kDir).mode == 1U); // DIR stays driven
}

TEST_CASE("stm32 joining: two motor outputs share a timer at one frequency only")
{
    Fresh fresh;
    core_os::Err err = core_os::kOk;
    auto first = mod_motor::hw::openPwmDir(1, kPwm, kDir, 20'000, err);
    REQUIRE(first != nullptr);
    CHECK(mod_motor::hw::openPwmDir(1, kPwm2, kDir2, 25'000, err) == nullptr);
    CHECK(err == kBusy);
    CHECK(analog(kPwm2));
    CHECK(analog(kDir2));
    auto second = mod_motor::hw::openPwmDir(1, kPwm2, kDir2, 20'000, err);
    REQUIRE(second != nullptr);
    CHECK(err == core_os::kOk);
    CHECK(first->releaseForce() == core_os::kOk);
    CHECK(outputMode(chip.tim[0], 1) == 6U);
    CHECK(outputMode(chip.tim[0], 2) == 4U); // the other one's force holds
    CHECK(second->write(0.5F) == core_os::kOk);
    CHECK(chip.tim[0].CCR1 == 0U);
    CHECK(chip.tim[0].CCR2 == 6'000U);
}

TEST_CASE("stm32 joining: motor, encoder and servo refuse pins that the timer isn't on")
{
    Fresh fresh;
    core_os::Err err = core_os::kOk;
    const auto refused = [&err](const auto &opened) { return opened == nullptr && err == kInvalid; };
    CHECK(refused(mod_motor::hw::openPwmDir(3, kPwm, kDir, 20'000, err)));
    CHECK(refused(mod_motor::hw::openPwmDir(1, kPwm, kPwm, 20'000, err)));
    CHECK(refused(mod_motor::hw::openPwmDir(1, kPwm, 0xFE, 20'000, err)));
    CHECK(refused(mod_motor::hw::openQuadrature(2, code('A', 6), code('A', 7), false, 0, err)));
    CHECK(refused(mod_motor::hw::openQuadrature(3, code('A', 6), code('B', 4), false, 0, err))); // both CH1
    CHECK(refused(mod_motor::hw::openQuadrature(3, code('B', 0), code('B', 1), false, 0, err))); // CH3 and CH4
    CHECK(refused(mod_servo::hw::openServoPwm(2, hc::kNoUnit, kPwm, 50, err)));
    CHECK(refused(mod_servo::hw::openServoPwm(1, 0, kPwm, 50, err))); // no LEDC timer here
    for (const uint8_t pin : {kPwm, kDir, code('A', 7), code('B', 4), code('B', 0), code('B', 1)}) {
        CAPTURE(pin);
        CHECK(state(pin).mode != 1U);
    }
    CHECK(analog(kPwm));
}

TEST_CASE("stm32 joining: an encoder counts up while A leads B, whichever channel A is on")
{
    Fresh fresh;
    constexpr uint8_t kCh1 = code('A', 0);
    constexpr uint8_t kCh2 = code('A', 1);
    for (const auto &[a, b] : {std::pair{kCh1, kCh2}, std::pair{kCh2, kCh1}}) {
        CAPTURE(a);
        h7_model::drive(a, false);
        h7_model::drive(b, false);
        core_os::Err err = core_os::kOk;
        const auto encoder = mod_motor::hw::openQuadrature(2, a, b, false, 0, err);
        REQUIRE(encoder != nullptr);
        mod_motor::hw::QuadratureSample sample;
        REQUIRE(encoder->read(sample) == core_os::kOk);
        CHECK(sample.count == 0);
        for (const auto &[pin, level] : {std::pair{a, true}, {b, true}, {a, false}, {b, false}, {a, true}}) {
            h7_model::drive(pin, level);
            h7_model::advance(1);
        }
        REQUIRE(encoder->read(sample) == core_os::kOk);
        CHECK(sample.count == 5);
        h7_model::drive(a, false); // and back
        h7_model::advance(1);
        REQUIRE(encoder->read(sample) == core_os::kOk);
        CHECK(sample.count == 4);
    }
}

TEST_CASE("stm32 joining: an encoder says when its filter can't be as long as asked")
{
    Fresh fresh;
    core_os::Err err = core_os::kOk;
    uint32_t applied_ns = 0;
    {
        const auto encoder = mod_motor::hw::openQuadrature(3, code('A', 6), code('A', 7), true, 1'000, err);
        REQUIRE(encoder != nullptr);
        CHECK_FALSE(encoder->glitchCapped(applied_ns));
        CHECK(applied_ns == 0U);
        CHECK(state(code('A', 6)).pull == 1U);
    }
    const auto encoder = mod_motor::hw::openQuadrature(3, code('A', 6), code('A', 7), false, 60'000, err);
    REQUIRE(encoder != nullptr);
    CHECK(encoder->glitchCapped(applied_ns));
    CHECK(applied_ns > 1'000U);
    CHECK(applied_ns < 60'000U);
    CHECK(state(code('A', 6)).pull == 0U);
}

TEST_CASE("stm32 joining: a servo's 16-bit duty is scaled to the timer's period, and stop holds it low")
{
    Fresh fresh;
    core_os::Err err = core_os::kOk;
    auto servo = mod_servo::hw::openServoPwm(3, hc::kNoUnit, code('B', 0), 50, err); // CH3
    REQUIRE(servo != nullptr);
    const TIM_TypeDef &tim3 = chip.tim[2];
    CHECK(pushPull(code('B', 0), 2));
    CHECK(outputMode(tim3, 3) == 4U);
    CHECK(tim3.PSC.value == 73U); // 240 MHz / 74 / 50 Hz is 64864.9
    CHECK(tim3.ARR.value + 1U == 64'865U);
    REQUIRE(servo->resolutionBits() == 16U);
    CHECK(servo->writeDuty(0x8000) == core_os::kOk);
    CHECK(tim3.CCR3 == 32'433U); // half, rounded
    CHECK(outputMode(tim3, 3) == 6U);
    CHECK(servo->stop() == core_os::kOk);
    CHECK(outputMode(tim3, 3) == 4U);
    CHECK(servo->writeDuty(0x4000) == core_os::kOk); // the next position ends the stop
    CHECK(tim3.CCR3 == 16'216U);
    CHECK(outputMode(tim3, 3) == 6U);
    servo.reset();
    CHECK(analog(code('B', 0)));
}

// Last: it leaves one of the two buffer sets taken, as the code under test means to.
TEST_CASE("stm32 joining: closing an SPI master whose transfer never ends keeps the unit and its buffers")
{
    Sending sending(1);
    bus_master::SpiMaster &master = sending.master;
    const int64_t before = now_us;
    CHECK(master.close() == 1U);
    CHECK(now_us - before >= 20'000); // it waited for the transfer first
    CHECK(output(kCs, false));
    CHECK(open(master, kSpi2) == kBusy);
    CHECK(open(master, kSpi3) == core_os::kOk);
    bus_master::SpiMaster other;
    CHECK(open(other, kSpi4) == kNoMem);
}
