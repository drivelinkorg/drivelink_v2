// The STM32 USART byte driver on a register model (tests/stm32_usart_shim)
// with a line model: the model holds the 16-byte FIFOs, raises the ISR flags
// the peripheral would, and calls the driver's interrupt entry point when an
// enabled interrupt's condition holds.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "stm32_usart/usart.hpp"
#include "stm32_usart/usart_math.hpp"
#include "stm32_usart/usart_regs.hpp"
#include "stm32h7xx.h"

namespace usart_shim {
RCC_TypeDef rcc;
uint32_t primask = 0;
unsigned primask_disables = 0;
uint32_t nvic_priority[kIrqs];
bool nvic_enabled[kIrqs];
unsigned nvic_pending_clears[kIrqs];
} // namespace usart_shim

namespace {

using namespace stm32_usart;
using namespace stm32_usart::regs;

// USART3 on APB1 and USART1 on APB2, with the H723's bits and IRQ numbers.
std::array<USART_TypeDef, 2> units_regs;

const std::array<UnitInfo, 2> &testUnits()
{
    static const std::array<UnitInfo, 2> table{{
        {3, reinterpret_cast<uintptr_t>(&units_regs[0]), Bus::Apb1, 18, 39},
        {1, reinterpret_cast<uintptr_t>(&units_regs[1]), Bus::Apb2, 4, 37},
    }};
    return table;
}

/// The peripheral's FIFOs and flags for the unit under test.
struct LineModel {
    USART_TypeDef *usart = nullptr;
    uint8_t unit = 0;
    std::deque<uint8_t> rx_fifo;
    std::deque<uint8_t> tx_fifo;
    /// PE, FE, NE, ORE, RTOF until cleared through ICR; TC (set at reset)
    /// until ICR's TCCF or a TDR write, and again once the TXFIFO has gone out.
    uint32_t latched = kIsrTc;
    std::vector<uint8_t> wire; ///< bytes sent
    std::vector<uint32_t> icr_writes;
    std::vector<uint32_t> rqr_writes;
    unsigned irqs = 0;
    unsigned wakes = 0;
    std::string violation;
    bool cr1_ue_at_pins = false;
    unsigned pins_calls = 0;
};

LineModel line;

USART_TypeDef *ownerOf(const void *reg, size_t offset)
{
    return reinterpret_cast<USART_TypeDef *>(const_cast<char *>(static_cast<const char *>(reg)) - offset);
}

bool enabled(uint32_t cr1_bit) { return (line.usart->CR1 & cr1_bit) != 0U; }
bool cr3(uint32_t bit) { return (line.usart->CR3 & bit) != 0U; }

uint32_t isrValue()
{
    uint32_t v = line.latched;
    if (!line.rx_fifo.empty()) { v |= kIsrRxfne; }
    if (line.tx_fifo.size() < kFifoDepth) { v |= kIsrTxfnf; }
    return v;
}

/// What would interrupt now, with the driver's enables.
bool pendingIrq()
{
    if (!usart_shim::nvic_enabled[39] && !usart_shim::nvic_enabled[37]) { return false; }
    const uint32_t isr = isrValue();
    const bool rx = cr3(kCr3Rxftie) && line.rx_fifo.size() >= kFifoDepth / 2U;
    const bool rto = enabled(kCr1Rtoie) && (isr & kIsrRtof) != 0U;
    const bool err = cr3(kCr3Eie) && (isr & (kIsrFe | kIsrNe | kIsrOre)) != 0U;
    const bool tx = cr3(kCr3Txftie) && line.tx_fifo.empty();
    return rx || rto || err || tx;
}

void serviceIrqs()
{
    for (int i = 0; i < 1000 && pendingIrq(); ++i) {
        ++line.irqs;
        stm32_usart::irq(line.unit);
    }
}

/// Bytes arrive on RX; `quiet` ends the burst with a receiver timeout.
void receive(const std::vector<uint8_t> &bytes, bool quiet = true, uint32_t error = 0)
{
    for (const uint8_t b : bytes) {
        if (line.rx_fifo.size() >= kFifoDepth) {
            line.latched |= kIsrOre; // the byte in the shift register is lost
        } else {
            line.rx_fifo.push_back(b);
            line.latched |= error;
        }
        serviceIrqs();
    }
    if (quiet && !bytes.empty()) {
        line.latched |= kIsrRtof;
        serviceIrqs();
    }
}

/// The transmitter sends the TXFIFO, a byte at a time, and the driver refills it.
void transmit()
{
    for (int i = 0; i < 100000 && !line.tx_fifo.empty(); ++i) {
        line.wire.push_back(line.tx_fifo.front());
        line.tx_fifo.pop_front();
        if (line.tx_fifo.empty()) { line.latched |= kIsrTc; } // the last frame is out
        serviceIrqs();
    }
}

void configurePins(void *context) noexcept
{
    auto *model = static_cast<LineModel *>(context);
    ++model->pins_calls;
    model->cr1_ue_at_pins = (model->usart->CR1 & (kCr1Ue | kCr1Te)) == (kCr1Ue | kCr1Te);
}

void wake(void *context) noexcept { ++static_cast<LineModel *>(context)->wakes; }

void resetModel(size_t index = 0)
{
    line = LineModel{};
    units_regs = {};
    usart_shim::rcc = RCC_TypeDef{};
    usart_shim::primask = 0;
    for (int i = 0; i < usart_shim::kIrqs; ++i) {
        usart_shim::nvic_priority[i] = 0;
        usart_shim::nvic_enabled[i] = false;
        usart_shim::nvic_pending_clears[i] = 0;
    }
    line.usart = &units_regs[index];
    line.unit = testUnits()[index].unit;
    setClocks(120'000'000, 120'000'000);
}

int32_t openLine(Usart &port, uint32_t baud = 921'600)
{
    return port.open(line.unit, baud, &configurePins, &line, &wake, &line);
}

std::vector<uint8_t> drain(Usart &port)
{
    std::vector<uint8_t> out(8192);
    out.resize(port.read(out));
    return out;
}

std::vector<uint8_t> pattern(size_t n, uint8_t start = 0)
{
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) { v[i] = static_cast<uint8_t>(start + i); }
    return v;
}

} // namespace

namespace stm32_usart {
std::span<const UnitInfo> units() noexcept { return testUnits(); }
} // namespace stm32_usart

namespace usart_shim {

uint32_t read(const void *reg, Reg which)
{
    switch (which) {
        case Reg::Isr: {
            CHECK(ownerOf(reg, offsetof(USART_TypeDef, ISR)) == line.usart);
            return isrValue();
        }
        case Reg::Rdr: {
            if (line.rx_fifo.empty()) {
                line.violation = "RDR read with the RXFIFO empty";
                return 0;
            }
            const uint8_t b = line.rx_fifo.front();
            line.rx_fifo.pop_front();
            return b;
        }
        default: return static_cast<const HookedReg<Reg::Isr> *>(reg)->value;
    }
}

void write(void *reg, Reg which, uint32_t value)
{
    switch (which) {
        case Reg::Icr:
            line.icr_writes.push_back(value);
            line.latched &= ~(value & (kIcrPecf | kIcrFecf | kIcrNecf | kIcrOrecf | kIcrRtocf | kIcrTccf));
            break;
        case Reg::Rqr:
            line.rqr_writes.push_back(value);
            if ((value & kRqrRxfrq) != 0U) { line.rx_fifo.clear(); }
            break;
        case Reg::Tdr:
            if (!enabled(kCr1Ue) || !enabled(kCr1Te)) { line.violation = "TDR written with TX off"; }
            if (line.tx_fifo.size() >= kFifoDepth) {
                line.violation = "TDR written with the TXFIFO full";
            } else {
                line.tx_fifo.push_back(static_cast<uint8_t>(value));
                line.latched &= ~kIsrTc; // a TDR write clears TC
            }
            break;
        default: static_cast<HookedReg<Reg::Isr> *>(reg)->value = value; break;
    }
}

} // namespace usart_shim

TEST_CASE("USART: open checks the unit, the clock and the rate, and sets the unit up before its pins")
{
    resetModel();
    Usart port;
    CHECK(port.open(2, 921'600, nullptr, nullptr, nullptr, nullptr) == kErrInvalidArg); // not in the table
    setClocks(0, 120'000'000);
    CHECK(openLine(port) == kErrInvalidArg); // no kernel clock
    setClocks(120'000'000, 120'000'000);
    CHECK(openLine(port, 8'000'000) == kErrInvalidArg); // BRR 15
    CHECK_FALSE(port.isOpen());
    CHECK(line.pins_calls == 0U);

    REQUIRE(openLine(port) == kOk);
    CHECK(port.isOpen());
    CHECK(port.unit() == 3U);
    CHECK(port.baud() == 921'600U);
    CHECK(line.usart->BRR == 130U);
    CHECK(line.usart->PRESC == 0U);
    CHECK(line.usart->CR1 == (kCr1Fifoen | kCr1Rtoie | kCr1Te | kCr1Re | kCr1Ue));
    CHECK(line.usart->CR2 == kCr2Rtoen);
    CHECK(line.usart->RTOR == kRxTimeoutBits);
    CHECK(line.usart->CR3 == (kCr3Eie | kCr3Rxftie | (kFifoHalf << kCr3RxftcfgPos) | (kFifoEmpty << kCr3TxftcfgPos)));
    CHECK(usart_shim::rcc.APB1LENR == (1U << 18U));
    CHECK(usart_shim::rcc.APB1LRSTR == 0U); // pulsed
    CHECK(usart_shim::nvic_enabled[39]);
    CHECK(usart_shim::nvic_priority[39] == kIrqPriority);
    CHECK(line.pins_calls == 1U);
    CHECK(line.cr1_ue_at_pins); // TX idles high before the pin is its AF
    REQUIRE(line.rqr_writes.size() == 1U);
    CHECK(line.rqr_writes[0] == kRqrRxfrq);
    REQUIRE_FALSE(line.icr_writes.empty());
    CHECK(line.icr_writes.back() == kIcrOpen);
    CHECK(port.txIdle()); // TC kept: idle before anything is sent

    Usart other;
    CHECK(other.open(3, 115'200, nullptr, nullptr, nullptr, nullptr) == kErrBusy);
    CHECK(openLine(port) == kErrBusy); // open twice
    CHECK(line.violation.empty());
}

TEST_CASE("USART: bytes reach the reader at the FIFO threshold and at the receiver timeout")
{
    resetModel();
    Usart port;
    REQUIRE(openLine(port) == kOk);

    receive(pattern(3), false);
    CHECK(line.irqs == 0U); // under the threshold, the line still busy
    CHECK(drain(port).empty());
    line.latched |= kIsrRtof; // then quiet
    serviceIrqs();
    CHECK(drain(port) == pattern(3));
    CHECK(line.wakes >= 1U);
    CHECK((line.latched & kIsrRtof) == 0U); // cleared

    const auto burst = pattern(100, 7);
    receive(burst);
    CHECK(drain(port) == burst);
    CHECK(port.takeErrors() == 0U);
    CHECK(port.counters().overruns == 0U);
    CHECK(line.violation.empty());
}

TEST_CASE("USART: errors are cleared, counted and reported once, and the bytes stay")
{
    resetModel();
    Usart port;
    REQUIRE(openLine(port) == kOk);

    receive({1, 2}, false, kIsrFe);
    CHECK((line.latched & kIsrFe) == 0U);
    receive({3}, true);
    CHECK(drain(port) == std::vector<uint8_t>{1, 2, 3});
    CHECK(port.takeErrors() == kErrorLine);
    CHECK(port.takeErrors() == 0U);
    CHECK(port.counters().line_errors >= 1U);

    // An overrun: the handler did not run before the FIFO filled.
    usart_shim::nvic_enabled[39] = false;
    receive(pattern(20), false);
    usart_shim::nvic_enabled[39] = true;
    serviceIrqs();
    CHECK(drain(port) == pattern(16));
    CHECK(port.takeErrors() == kErrorOverflow);
    CHECK(port.counters().overruns == 1U);
    CHECK(line.violation.empty());
}

TEST_CASE("USART: a full RX ring drops and counts what does not fit, and keeps the rest in order")
{
    resetModel();
    Usart port;
    REQUIRE(openLine(port) == kOk);
    const auto bytes = pattern(kRxRingBytes + 40, 3);
    receive(bytes);
    const auto got = drain(port);
    CHECK(got == std::vector<uint8_t>(bytes.begin(), bytes.begin() + kRxRingBytes));
    CHECK(port.counters().ring_overflows == 40U);
    CHECK(port.takeErrors() == kErrorOverflow);
    receive({9});
    CHECK(drain(port) == std::vector<uint8_t>{9});
}

TEST_CASE("USART: writes queue whole or not at all, and the TXFIFO interrupt sends them in order")
{
    resetModel();
    Usart port;
    REQUIRE(openLine(port) == kOk);
    CHECK(port.txIdle());

    const auto frame = pattern(40, 0x20);
    REQUIRE(port.write(frame));
    CHECK(line.tx_fifo.size() == kFifoDepth); // started at once
    CHECK(cr3(kCr3Txftie));
    CHECK_FALSE(port.txIdle());
    transmit();
    CHECK(line.wire == frame);
    CHECK_FALSE(cr3(kCr3Txftie)); // off once the ring is empty
    CHECK(port.txIdle());

    // A short one never arms the interrupt.
    line.wire.clear();
    REQUIRE(port.write(pattern(5)));
    CHECK_FALSE(cr3(kCr3Txftie));
    transmit();
    CHECK(line.wire == pattern(5));

    // The ring: all or nothing.
    line.wire.clear();
    CHECK(port.writeSpace() == kTxRingBytes);
    CHECK_FALSE(port.write(pattern(kTxRingBytes + 1)));
    REQUIRE(port.write(pattern(kTxRingBytes)));
    CHECK(port.writeSpace() == kFifoDepth); // 16 went straight to the FIFO
    CHECK_FALSE(port.write(pattern(kFifoDepth + 1)));
    REQUIRE(port.write(pattern(kFifoDepth, 0x80)));
    CHECK(port.writeSpace() == 0U);
    CHECK_FALSE(port.write(pattern(1)));
    transmit();
    auto expected = pattern(kTxRingBytes);
    const auto tail = pattern(kFifoDepth, 0x80);
    expected.insert(expected.end(), tail.begin(), tail.end());
    CHECK(line.wire == expected);
    CHECK(port.txIdle());
    CHECK(line.violation.empty());
}

TEST_CASE("USART: close stops the unit and the interrupt, and the unit opens again")
{
    resetModel();
    Usart port;
    REQUIRE(openLine(port) == kOk);
    port.close();
    CHECK_FALSE(port.isOpen());
    CHECK_FALSE(usart_shim::nvic_enabled[39]);
    CHECK(line.usart->CR1 == 0U);
    CHECK(usart_shim::rcc.APB1LENR == 0U);
    CHECK_FALSE(port.write(pattern(2)));
    CHECK(port.read(std::span<uint8_t>{}) == 0U);
    stm32_usart::irq(3); // nobody holds it
    port.close();        // idempotent
    CHECK(usart_shim::primask == 0U);

    resetModel(1);
    REQUIRE(openLine(port, 3'000'000) == kOk);
    CHECK(port.unit() == 1U);
    CHECK(line.usart->BRR == 40U);
    CHECK(usart_shim::rcc.APB2ENR == (1U << 4U));
    receive(pattern(10));
    CHECK(drain(port) == pattern(10));
    stm32_usart::irq(11); // past the table
    stm32_usart::irq(0);
}
