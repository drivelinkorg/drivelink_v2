// The STM32 I2C v2 master on a register model (tests/stm32_h7_model) with a
// byte-level bus and slave model (i2c_bus.hpp there).
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

#include "i2c_bus.hpp"
#include "stm32_i2c/i2c_regs.hpp"
#include "stm32_i2c/master.hpp"
#include "stm32h7xx.h"

namespace {

using namespace stm32_i2c;
using namespace stm32_i2c::regs;
using namespace i2c_bus;

// I2C1 and I2C2 on APB1, I2C4 on APB4, with the H723's bits and IRQ numbers.
auto &units_regs = h7_model::chip.i2c;

const std::array<UnitInfo, 3> &testUnits()
{
    static const std::array<UnitInfo, 3> table{{
        {1, reinterpret_cast<uintptr_t>(&units_regs[0]), Bus::Apb1, 21, 31, 32},
        {2, reinterpret_cast<uintptr_t>(&units_regs[1]), Bus::Apb1, 22, 33, 34},
        {4, reinterpret_cast<uintptr_t>(&units_regs[3]), Bus::Apb4, 7, 95, 96},
    }};
    return table;
}

struct Fresh {
    h7_model::Session session{&bus_link};
    Fresh()
    {
        connect(units_regs[0], 1);
        setClocks(120'000'000, 120'000'000);
    }
};

constexpr uint32_t kTimingr = 0x20F9411DU;

uint32_t cr2Nbytes() { return (units_regs[0].CR2.value & kCr2Nbytes) >> kCr2NbytesPos; }

std::vector<uint8_t> pattern(size_t len, uint8_t seed)
{
    std::vector<uint8_t> out(len);
    for (size_t i = 0; i < len; ++i) { out[i] = static_cast<uint8_t>(seed + i * 7U); }
    return out;
}

} // namespace

std::span<const UnitInfo> stm32_i2c::units() noexcept { return testUnits(); }

// -- open and close ------------------------------------------------------------

TEST_CASE("stm32 i2c: open enables the unit, its interrupts at priority 6, and claims it")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    CHECK(master.isOpen());
    CHECK(master.unit() == 1);
    CHECK((h7_model::chip.rcc.APB1LENR & (1U << 21)) != 0U);
    CHECK((h7_model::chip.rcc.APB1LRSTR & (1U << 21)) == 0U); // the reset pulse ended
    CHECK(units_regs[0].CR1.value == (kCr1Interrupts | kCr1Pe));
    for (const int irq : {31, 32}) {
        CHECK(irq_shim::state.enabled[irq]);
        CHECK(irq_shim::state.priority[irq] == 6U);
        CHECK(irq_shim::state.pending_clears[irq] == 1U);
    }
    CHECK(irq_shim::state.primask == 0U);

    Master other;
    CHECK(other.open(1) == kErrBusy); // the unit is taken
    CHECK(master.open(2) == kErrBusy); // this master already holds one
    CHECK(other.open(2) == kOk);

    master.close();
    CHECK_FALSE(master.isOpen());
    CHECK((h7_model::chip.rcc.APB1LENR & (1U << 21)) == 0U);
    CHECK(units_regs[0].CR1.value == 0U);
    CHECK_FALSE(irq_shim::state.enabled[31]);
    CHECK_FALSE(irq_shim::state.enabled[32]);
    CHECK((h7_model::chip.rcc.APB1LENR & (1U << 22)) != 0U); // I2C2 untouched
    master.close(); // idempotent
    CHECK(other.open(1) == kErrBusy); // still holding I2C2
    Master third;
    CHECK(third.open(1) == kOk); // released by close
}

TEST_CASE("stm32 i2c: I2C4 sits on APB4 with its own kernel clock")
{
    Fresh fresh;
    Master master;
    setClocks(120'000'000, 0);
    CHECK(master.open(4) == kErrInvalidArg); // no kernel clock
    setClocks(120'000'000, 64'000'000);
    REQUIRE(master.open(4) == kOk);
    CHECK((h7_model::chip.rcc.APB4ENR & (1U << 7)) != 0U);
    CHECK(h7_model::chip.rcc.APB1LENR == 0U);
    CHECK(clockHz(*findUnit(4)) == 64'000'000U);
    CHECK(irq_shim::state.priority[95] == 6U);
}

TEST_CASE("stm32 i2c: unknown units and bad arguments are refused")
{
    Fresh fresh;
    Master master;
    CHECK(master.open(3) == kErrInvalidArg); // not in the table
    CHECK(master.open(0) == kErrInvalidArg);
    const std::array<uint8_t, 1> one{0};
    std::array<uint8_t, 1> in{};
    CHECK(master.transfer(0x28, kTimingr, one, in, 10) == kErrInvalidArg); // not open
    REQUIRE(master.open(1) == kOk);
    CHECK(master.transfer(0x80, kTimingr, one, in, 10) == kErrInvalidArg);
    CHECK(master.transfer(0x28, kTimingr, {}, {}, 10) == kErrInvalidArg);
    CHECK(bus.starts.empty());
}

TEST_CASE("stm32 i2c: open configures pins after claim and before PE")
{
    Fresh fresh;
    Master master;
    Master other;
    int configured = 0;
    const auto configure = [](void *context) noexcept {
        CHECK((units_regs[0].CR1.value & kCr1Pe) == 0U);
        ++*static_cast<int *>(context);
    };
    REQUIRE(master.open(1, configure, &configured) == kOk);
    CHECK((units_regs[0].CR1.value & kCr1Pe) != 0U);
    CHECK(other.open(1, configure, &configured) == kErrBusy);
    CHECK(configured == 1);
}

// -- transfers -------------------------------------------------------------------

TEST_CASE("stm32 i2c: TIMINGR is written with PE cleared, once per value")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.to_send = {0xA0};
    std::array<uint8_t, 1> in{};
    REQUIRE(master.transfer(0x28, kTimingr, {}, in, 10) == kOk);
    CHECK(units_regs[0].TIMINGR.value == kTimingr);
    CHECK((units_regs[0].CR1.value & kCr1Pe) != 0U);
    CHECK(units_regs[0].CR1.value == (kCr1Interrupts | kCr1Pe));
}

TEST_CASE("stm32 i2c: a one-byte read")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.to_send = {0xA0};
    std::array<uint8_t, 1> in{};
    CHECK(master.transfer(0x28, kTimingr, {}, in, 10) == kOk);
    CHECK(bus.violation.empty());
    CHECK(in[0] == 0xA0);
    REQUIRE(bus.starts.size() == 1);
    CHECK(bus.starts[0].read);
    CHECK(bus.starts[0].address == 0x28);
    CHECK(bus.starts[0].nbytes == 1);
    CHECK(bus.starts[0].autoend);
    CHECK_FALSE(bus.starts[0].reload);
    CHECK(bus.stopf_raised == 1);
    CHECK((units_regs[0].ISR.value & kIsrStopf) == 0U); // cleared by the driver
}

TEST_CASE("stm32 i2c: a register write then a 54-byte read with a repeated START")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.to_send = pattern(54, 3);
    const std::array<uint8_t, 1> reg{0x08};
    std::vector<uint8_t> in(54);
    CHECK(master.transfer(0x28, kTimingr, reg, in, 10) == kOk);
    CHECK(bus.violation.empty());
    CHECK(bus.received == std::vector<uint8_t>{0x08});
    CHECK(in == bus.to_send);
    REQUIRE(bus.starts.size() == 2);
    CHECK_FALSE(bus.starts[0].read);
    CHECK(bus.starts[0].nbytes == 1);
    CHECK_FALSE(bus.starts[0].autoend); // ends at TC for the repeated START
    CHECK(bus.starts[0].tx_preloaded);
    CHECK(bus.starts[1].read);
    CHECK(bus.starts[1].nbytes == 54);
    CHECK(bus.starts[1].autoend);
    CHECK(bus.stops_requested == 0);   // AUTOEND sent the STOP
    CHECK(bus.stopf_raised == 1);
}

TEST_CASE("stm32 i2c: a 276-byte read continues with RELOAD")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.to_send = pattern(276, 11);
    std::vector<uint8_t> in(276);
    CHECK(master.transfer(0x28, kTimingr, {}, in, 10) == kOk);
    CHECK(bus.violation.empty());
    CHECK(in == bus.to_send);
    REQUIRE(bus.starts.size() == 1);
    CHECK(bus.starts[0].nbytes == 255);
    CHECK(bus.starts[0].reload);
    CHECK_FALSE(bus.starts[0].autoend);
    CHECK(cr2Nbytes() == 21U); // the second chunk
    CHECK((units_regs[0].CR2.value & kCr2Autoend) != 0U);
    CHECK((units_regs[0].CR2.value & kCr2Reload) == 0U);
    CHECK(bus.stopf_raised == 1);
}

TEST_CASE("stm32 i2c: a write-only transfer, short and over 255 bytes")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    const std::vector<uint8_t> out = pattern(3, 40);
    CHECK(master.transfer(0x28, kTimingr, out, {}, 10) == kOk);
    CHECK(bus.violation.empty());
    CHECK(bus.received == out);
    REQUIRE(bus.starts.size() == 1);
    CHECK(bus.starts[0].autoend);
    CHECK(bus.starts[0].tx_preloaded);

    bus.received.clear();
    bus.starts.clear();
    const std::vector<uint8_t> big = pattern(300, 1);
    CHECK(master.transfer(0x28, kTimingr, big, {}, 10) == kOk);
    CHECK(bus.violation.empty());
    CHECK(bus.received == big);
    REQUIRE(bus.starts.size() == 1);
    CHECK(bus.starts[0].nbytes == 255);
    CHECK(bus.starts[0].reload);
    CHECK(cr2Nbytes() == 45U);
}

TEST_CASE("stm32 i2c: a NACK on the address gives kErrIo and the hardware STOP ends it")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.slave_address = 0x29;
    const std::array<uint8_t, 2> out{1, 2};
    std::array<uint8_t, 4> in{};
    CHECK(master.transfer(0x28, kTimingr, out, in, 10) == kErrIo);
    CHECK(bus.violation.empty());
    CHECK(bus.received.empty());
    CHECK(bus.starts.size() == 1); // no repeated START after the NACK
    CHECK(bus.stops_requested == 0);
    CHECK(bus.stopf_raised == 1);
    CHECK(bus.txdr_flushes >= 2); // before START and after the NACK
    CHECK((units_regs[0].ISR.value & (kIsrNackf | kIsrStopf)) == 0U);
    CHECK(master.unitResets() == 0);

    // A read-only transfer to a missing device NACKs the same way.
    CHECK(master.transfer(0x28, kTimingr, {}, in, 10) == kErrIo);
}

TEST_CASE("stm32 i2c: a NACK mid-write gives kErrIo after the bytes the slave took")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.nack_received_at = 2;
    const std::vector<uint8_t> out = pattern(5, 9);
    std::array<uint8_t, 2> in{};
    CHECK(master.transfer(0x28, kTimingr, out, in, 10) == kErrIo);
    CHECK(bus.violation.empty());
    CHECK(bus.received == std::vector<uint8_t>(out.begin(), out.begin() + 2));
    CHECK(bus.starts.size() == 1);
    CHECK(bus.stopf_raised == 1);

    // The unit carries on: the next transfer goes through.
    bus.nack_received_at = -1;
    bus.received.clear();
    CHECK(master.transfer(0x28, kTimingr, out, {}, 10) == kOk);
    CHECK(bus.received == out);
}

TEST_CASE("stm32 i2c: a timeout resets PE and the unit works again")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.to_send = pattern(10, 5);
    bus.stall_at = 4;
    std::vector<uint8_t> in(10);
    CHECK(master.transfer(0x28, kTimingr, {}, in, 10) == kErrTimeout);
    CHECK(bus.violation.empty());
    CHECK(master.unitResets() == 1);
    CHECK(units_regs[0].CR1.value == (kCr1Interrupts | kCr1Pe)); // PE back on

    // A late event after the timeout is cleared and ignored.
    units_regs[0].ISR.value |= kIsrStopf;
    stm32_i2c::eventIrq(1);
    CHECK((units_regs[0].ISR.value & kIsrStopf) == 0U);
    CHECK_FALSE(bus.notified);

    bus.stall_at = -1;
    bus.send_pos = 0;
    bus.wire_index = 0;
    CHECK(master.transfer(0x28, kTimingr, {}, in, 10) == kOk);
    CHECK(in == bus.to_send);
    CHECK(master.unitResets() == 1);
}

TEST_CASE("stm32 i2c: a BUSY left set before a transfer resets PE and the transfer runs")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.to_send = pattern(2, 3);
    std::array<uint8_t, 2> in{};
    // The first transfer writes TIMINGR, whose own PE cycle would clear BUSY.
    REQUIRE(master.transfer(0x28, kTimingr, {}, in, 10) == kOk);
    CHECK(master.unitResets() == 0);

    units_regs[0].ISR.value |= kIsrBusy; // a START seen on the lines, with no STOP
    in = {};
    bus.send_pos = 0;
    CHECK(master.transfer(0x28, kTimingr, {}, in, 10) == kOk);
    CHECK(std::equal(in.begin(), in.end(), bus.to_send.begin()));
    CHECK(master.unitResets() == 1);
    CHECK((units_regs[0].ISR.value & kIsrBusy) == 0U);

    bus.send_pos = 0;
    CHECK(master.transfer(0x28, kTimingr, {}, in, 10) == kOk);
    CHECK(master.unitResets() == 1); // one reset for one stale BUSY
}

TEST_CASE("stm32 i2c: a BERR is cleared and counted and the transfer goes on (ES0491 2.18.2)")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.to_send = pattern(8, 2);
    bus.berr_at = 3;
    std::vector<uint8_t> in(8);
    CHECK(master.transfer(0x28, kTimingr, {}, in, 10) == kOk);
    CHECK(bus.violation.empty());
    CHECK(in == bus.to_send);
    CHECK(master.busErrors() == 1);
    CHECK((units_regs[0].ISR.value & kIsrBerr) == 0U);
    CHECK(master.unitResets() == 0);
}

TEST_CASE("stm32 i2c: a BERR does not hide a stalled transfer's timeout")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.to_send = pattern(8, 2);
    bus.berr_at = 2;
    bus.stall_at = 3;
    std::array<uint8_t, 8> in{};
    CHECK(master.transfer(0x28, kTimingr, {}, in, 10) == kErrTimeout);
    CHECK(bus.violation.empty());
    CHECK(master.busErrors() == 1);
    CHECK(master.unitResets() == 1);
}

TEST_CASE("stm32 i2c: arbitration loss gives kErrIo and resets the unit")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.arlo_at = 1;
    const std::vector<uint8_t> out = pattern(4, 1);
    CHECK(master.transfer(0x28, kTimingr, out, {}, 10) == kErrIo);
    CHECK(bus.violation.empty());
    CHECK(master.unitResets() == 1);
    CHECK((units_regs[0].ISR.value & kIsrArlo) == 0U);
    CHECK(units_regs[0].CR1.value == (kCr1Interrupts | kCr1Pe));
}

TEST_CASE("stm32 i2c: a timeout costs one wait")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.stall_at = 0;
    std::array<uint8_t, 4> in{};
    CHECK(master.transfer(0x28, kTimingr, {}, in, 10) == kErrTimeout);
    CHECK(bus.violation.empty());
    CHECK(bus.waits == 1);
    CHECK(master.unitResets() == 1);
}

/// A four-byte read that must succeed after `waits` waits.
static void checkRead(Master &master, unsigned waits)
{
    bus.to_send = pattern(4, 6);
    bus.send_pos = 0;
    bus.wire_index = 0;
    bus.waits = 0;
    std::vector<uint8_t> in(4);
    CHECK(master.transfer(0x28, kTimingr, {}, in, 10) == kOk);
    CHECK(bus.violation.empty());
    CHECK(in == bus.to_send);
    CHECK(bus.waits == waits);
    CHECK(master.unitResets() == 0);
}

TEST_CASE("stm32 i2c: a stray wake-up does not end a pending transfer")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.stray_wakes = 1;
    checkRead(master, 2);

    // Stray wake-ups cannot hold the caller: the second wait is the last.
    bus.stray_wakes = 5;
    bus.stall_at = 0;
    bus.waits = 0;
    std::array<uint8_t, 4> in{};
    CHECK(master.transfer(0x28, kTimingr, {}, in, 10) == kErrTimeout);
    CHECK(bus.waits == 2);
    CHECK(master.unitResets() == 1);
}

TEST_CASE("stm32 i2c: a transfer that completes as its wait times out returns its result")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    bus.complete_after_wait = true;
    checkRead(master, 1);
    CHECK(bus.notified); // left over

    // The next transfer drops the leftover notification before it waits.
    checkRead(master, 1);
}

TEST_CASE("stm32 i2c: interrupts for a closed unit do nothing")
{
    Fresh fresh;
    units_regs[0].ISR.value |= kIsrStopf;
    stm32_i2c::eventIrq(1);
    stm32_i2c::errorIrq(1);
    stm32_i2c::eventIrq(7);
    stm32_i2c::eventIrq(200);
    CHECK((units_regs[0].ISR.value & kIsrStopf) != 0U);
}
