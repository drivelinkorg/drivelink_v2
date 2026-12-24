// The STM32 I2C v2 master on a register model (tests/stm32_i2c_shim) with a
// byte-level bus and slave model: the model raises the ISR flags the
// peripheral would, calls the driver's interrupt entry points and checks
// that the driver serves each flag before the bus moves on.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

#include "stm32_i2c/i2c_regs.hpp"
#include "stm32_i2c/master.hpp"
#include "stm32h7xx.h"

namespace i2c_shim {
RCC_TypeDef rcc;
uint32_t primask = 0;
uint32_t nvic_priority[kIrqs];
bool nvic_enabled[kIrqs];
unsigned nvic_pending_clears[kIrqs];
} // namespace i2c_shim

namespace {

using namespace stm32_i2c;
using namespace stm32_i2c::regs;

// I2C1 and I2C2 on APB1, I2C4 on APB4, with the H723's bits and IRQ numbers.
std::array<I2C_TypeDef, 3> units_regs;

const std::array<UnitInfo, 3> &testUnits()
{
    static const std::array<UnitInfo, 3> table{{
        {1, reinterpret_cast<uintptr_t>(&units_regs[0]), Bus::Apb1, 21, 31, 32},
        {2, reinterpret_cast<uintptr_t>(&units_regs[1]), Bus::Apb1, 22, 33, 34},
        {4, reinterpret_cast<uintptr_t>(&units_regs[2]), Bus::Apb4, 7, 95, 96},
    }};
    return table;
}

struct StartLog {
    uint8_t address = 0;
    bool read = false;
    uint32_t nbytes = 0;
    bool reload = false;
    bool autoend = false;
    bool tx_preloaded = false; ///< a write phase found its first byte in TXDR (ES0491 §2.18.4)
};

/// The bus, the slave and the peripheral's sequencing for the unit under test.
struct BusModel {
    I2C_TypeDef *i2c = nullptr;
    uint8_t unit = 0;

    // The slave.
    uint8_t slave_address = 0x28;
    std::vector<uint8_t> received;   ///< bytes the slave acknowledged
    std::vector<uint8_t> to_send;    ///< bytes the slave returns on reads
    size_t send_pos = 0;
    int nack_received_at = -1;       ///< NACK the data byte that would be received[this]
    int stall_at = -1;               ///< the bus stops before the byte with this wire index
    int berr_at = -1;                ///< a spurious BERR before the byte with this wire index
    int arlo_at = -1;                ///< arbitration lost at the byte with this wire index

    // The peripheral.
    bool active = false;
    bool address_phase = false;
    bool reading = false;
    uint32_t left = 0;
    bool reload = false;
    bool autoend = false;
    bool stop_pending = false;
    bool txdr_full = false;
    uint8_t txdr = 0;
    int wire_index = 0;

    // What happened.
    std::vector<StartLog> starts;
    unsigned stops_requested = 0;
    unsigned txdr_flushes = 0;
    unsigned stopf_raised = 0;
    unsigned irqs = 0;
    bool notified = false;
    unsigned waits = 0;
    unsigned stray_wakes = 0;        ///< waits that end notified before the bus moves
    bool complete_after_wait = false; ///< the next wait times out, then the transfer completes
    std::string violation;
};

BusModel bus;
int task_token = 0;

I2C_TypeDef *ownerOf(const void *reg, size_t offset)
{
    return reinterpret_cast<I2C_TypeDef *>(const_cast<char *>(static_cast<const char *>(reg)) - offset);
}

bool pe() { return (bus.i2c->CR1.value & kCr1Pe) != 0U; }
uint32_t &isr() { return bus.i2c->ISR.value; }

void irq(bool error)
{
    ++bus.irqs;
    if (error) {
        stm32_i2c::errorIrq(bus.unit);
    } else {
        stm32_i2c::eventIrq(bus.unit);
    }
}

void raise(uint32_t flags, bool error = false)
{
    isr() |= flags;
    if ((flags & kIsrStopf) != 0U) { ++bus.stopf_raised; }
    irq(error);
}

/// NACK: the master sends STOP by itself (RM0468).
void nack()
{
    bus.active = false;
    raise(kIsrNackf);
    if ((isr() & kIsrNackf) != 0U) { bus.violation = "NACKF not cleared"; }
    raise(kIsrStopf);
}

/// Move the bus until the master is notified, waits on the driver, or stalls.
void run()
{
    for (int guard = 0; guard < 100'000 && !bus.notified && bus.violation.empty(); ++guard) {
        if (!pe()) { return; }
        if (bus.stall_at >= 0 && bus.wire_index >= bus.stall_at) { return; }
        if (bus.stop_pending) {
            bus.stop_pending = false;
            bus.active = false;
            raise(kIsrStopf);
            continue;
        }
        if (!bus.active) { return; }
        if (bus.address_phase) {
            bus.address_phase = false;
            if (bus.starts.back().address != bus.slave_address) { nack(); }
            continue;
        }
        if (bus.left == 0U) {
            if (bus.reload) {
                raise(kIsrTcr);
                if ((isr() & kIsrTcr) != 0U) { bus.violation = "TCR not served"; }
            } else if (bus.autoend) {
                bus.active = false;
                raise(kIsrStopf);
            } else {
                bus.active = false;
                raise(kIsrTc);
                if ((isr() & kIsrTc) != 0U) { bus.violation = "TC not served"; }
            }
            continue;
        }
        if (bus.wire_index == bus.berr_at) { raise(kIsrBerr, true); }
        if (bus.wire_index == bus.arlo_at) {
            bus.active = false; // the other master has the bus; no STOP from us
            raise(kIsrArlo, true);
            return;
        }
        if (!bus.reading) {
            if (!bus.txdr_full) {
                raise(kIsrTxis | kIsrTxe);
                if (!bus.txdr_full) {
                    bus.violation = "TXIS not served";
                    return;
                }
            }
            const uint8_t byte = bus.txdr;
            bus.txdr_full = false;
            isr() |= kIsrTxe;
            ++bus.wire_index;
            --bus.left;
            if (static_cast<int>(bus.received.size()) == bus.nack_received_at) {
                nack();
                continue;
            }
            bus.received.push_back(byte);
        } else {
            if ((isr() & kIsrRxne) != 0U) {
                bus.violation = "RXNE not served";
                return;
            }
            bus.i2c->RXDR.value = bus.send_pos < bus.to_send.size() ? bus.to_send[bus.send_pos++] : 0xFFU;
            ++bus.wire_index;
            --bus.left;
            if (bus.left == 0U && bus.reload) {
                // The last byte of a chunk and TCR in one interrupt.
                raise(kIsrRxne | kIsrTcr);
                if ((isr() & kIsrTcr) != 0U) { bus.violation = "TCR not served"; }
            } else {
                raise(kIsrRxne);
            }
            if ((isr() & kIsrRxne) != 0U) { bus.violation = "RXNE not served"; }
        }
    }
}

struct Fresh {
    Fresh()
    {
        units_regs = {};
        i2c_shim::rcc = RCC_TypeDef{};
        i2c_shim::primask = 0;
        for (int i = 0; i < i2c_shim::kIrqs; ++i) {
            i2c_shim::nvic_priority[i] = 0;
            i2c_shim::nvic_enabled[i] = false;
            i2c_shim::nvic_pending_clears[i] = 0;
        }
        bus = BusModel{};
        bus.i2c = &units_regs[0];
        bus.unit = 1;
        for (auto &regs : units_regs) { regs.ISR.value = kIsrTxe; }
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

// -- the register model --------------------------------------------------------

uint32_t i2c_shim::read(const void *reg, Reg which)
{
    switch (which) {
    case Reg::Cr2: return ownerOf(reg, offsetof(I2C_TypeDef, CR2))->CR2.value;
    case Reg::Isr: return ownerOf(reg, offsetof(I2C_TypeDef, ISR))->ISR.value;
    case Reg::Icr: return 0;
    case Reg::Rxdr: {
        I2C_TypeDef *i2c = ownerOf(reg, offsetof(I2C_TypeDef, RXDR));
        i2c->ISR.value &= ~kIsrRxne;
        return i2c->RXDR.value;
    }
    case Reg::Txdr: return 0;
    }
    return 0;
}

void i2c_shim::writeCr1(void *reg, uint32_t value)
{
    I2C_TypeDef *i2c = ownerOf(reg, offsetof(I2C_TypeDef, CR1));
    i2c->CR1.value = value;
    if ((value & kCr1Pe) != 0U) { return; }
    // RM0468's software reset: the transfer stops and the flags, BUSY too, take their reset values.
    i2c->ISR.value = kIsrTxe;
    if (i2c == bus.i2c) {
        bus.active = false;
        bus.stop_pending = false;
        bus.txdr_full = false;
    }
}

void i2c_shim::write(void *reg, Reg which, uint32_t value)
{
    switch (which) {
    case Reg::Cr2: {
        I2C_TypeDef *i2c = ownerOf(reg, offsetof(I2C_TypeDef, CR2));
        i2c->CR2.value = value & ~(kCr2Start | kCr2Stop);
        if (i2c != bus.i2c) { return; }
        const uint32_t nbytes = (value & kCr2Nbytes) >> kCr2NbytesPos;
        if ((value & kCr2Start) != 0U) {
            // The model sets BUSY only for a stale one: the START then waits for a bus that never gets free.
            if ((i2c->ISR.value & kIsrBusy) != 0U) { return; }
            StartLog log;
            log.address = static_cast<uint8_t>((value >> 1U) & 0x7FU);
            log.read = (value & kCr2RdWrn) != 0U;
            log.nbytes = nbytes;
            log.reload = (value & kCr2Reload) != 0U;
            log.autoend = (value & kCr2Autoend) != 0U;
            log.tx_preloaded = !log.read && bus.txdr_full;
            bus.starts.push_back(log);
            bus.active = true;
            bus.address_phase = true;
            bus.reading = log.read;
            bus.left = nbytes;
            bus.reload = log.reload;
            bus.autoend = log.autoend;
            i2c->ISR.value &= ~kIsrTc;
        } else if ((value & kCr2Stop) != 0U) {
            ++bus.stops_requested;
            bus.stop_pending = true;
            i2c->ISR.value &= ~kIsrTc;
        } else if ((i2c->ISR.value & kIsrTcr) != 0U) {
            // Writing NBYTES clears TCR and goes on with the next chunk.
            bus.left = nbytes;
            bus.reload = (value & kCr2Reload) != 0U;
            bus.autoend = (value & kCr2Autoend) != 0U;
            i2c->ISR.value &= ~kIsrTcr;
        }
        return;
    }
    case Reg::Isr: {
        I2C_TypeDef *i2c = ownerOf(reg, offsetof(I2C_TypeDef, ISR));
        if ((value & kIsrTxe) != 0U) {
            i2c->ISR.value |= kIsrTxe;
            if (i2c == bus.i2c) {
                bus.txdr_full = false;
                ++bus.txdr_flushes;
            }
        }
        return;
    }
    case Reg::Icr: {
        I2C_TypeDef *i2c = ownerOf(reg, offsetof(I2C_TypeDef, ICR));
        i2c->ISR.value &= ~(value & kIcrAll);
        return;
    }
    case Reg::Rxdr: return;
    case Reg::Txdr: {
        I2C_TypeDef *i2c = ownerOf(reg, offsetof(I2C_TypeDef, TXDR));
        i2c->TXDR.value = value & 0xFFU;
        i2c->ISR.value &= ~(kIsrTxe | kIsrTxis);
        if (i2c == bus.i2c) {
            bus.txdr_full = true;
            bus.txdr = static_cast<uint8_t>(value);
        }
        return;
    }
    }
}

std::span<const UnitInfo> stm32_i2c::units() noexcept { return testUnits(); }

// -- the task notification, on the model ------------------------------------

void *stm32_i2c::os::currentTask() noexcept { return &task_token; }
void stm32_i2c::os::clearNotify() noexcept { bus.notified = false; }

bool stm32_i2c::os::waitNotify(uint32_t) noexcept
{
    ++bus.waits;
    if (bus.stray_wakes != 0U) {
        --bus.stray_wakes;
        return true;
    }
    run();
    if (bus.complete_after_wait) {
        bus.complete_after_wait = false;
        return false; // the notification stays set, as the interrupt came after the wait
    }
    const bool got = bus.notified;
    bus.notified = false;
    return got;
}

void stm32_i2c::os::notifyFromIsr(void *task) noexcept
{
    if (task == &task_token) { bus.notified = true; }
}

// -- open and close ------------------------------------------------------------

TEST_CASE("stm32 i2c: open enables the unit, its interrupts at priority 6, and claims it")
{
    Fresh fresh;
    Master master;
    REQUIRE(master.open(1) == kOk);
    CHECK(master.isOpen());
    CHECK(master.unit() == 1);
    CHECK((i2c_shim::rcc.APB1LENR & (1U << 21)) != 0U);
    CHECK((i2c_shim::rcc.APB1LRSTR & (1U << 21)) == 0U); // the reset pulse ended
    CHECK(units_regs[0].CR1.value == (kCr1Interrupts | kCr1Pe));
    for (const int irq : {31, 32}) {
        CHECK(i2c_shim::nvic_enabled[irq]);
        CHECK(i2c_shim::nvic_priority[irq] == 6U);
        CHECK(i2c_shim::nvic_pending_clears[irq] == 1U);
    }
    CHECK(i2c_shim::primask == 0U);

    Master other;
    CHECK(other.open(1) == kErrBusy); // the unit is taken
    CHECK(master.open(2) == kErrBusy); // this master already holds one
    CHECK(other.open(2) == kOk);

    master.close();
    CHECK_FALSE(master.isOpen());
    CHECK((i2c_shim::rcc.APB1LENR & (1U << 21)) == 0U);
    CHECK(units_regs[0].CR1.value == 0U);
    CHECK_FALSE(i2c_shim::nvic_enabled[31]);
    CHECK_FALSE(i2c_shim::nvic_enabled[32]);
    CHECK((i2c_shim::rcc.APB1LENR & (1U << 22)) != 0U); // I2C2 untouched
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
    CHECK((i2c_shim::rcc.APB4ENR & (1U << 7)) != 0U);
    CHECK(i2c_shim::rcc.APB1LENR == 0U);
    CHECK(clockHz(*findUnit(4)) == 64'000'000U);
    CHECK(i2c_shim::nvic_priority[95] == 6U);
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
    CHECK(units_regs[0].TIMINGR == kTimingr);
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
