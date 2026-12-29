// The STM32 I2C v1 target (i2c_v1_slave, aux_controller/D-18, aux_controller/D-19) on a
// register model (tests/stm32_i2c_v1_shim) acting as the peripheral and a
// master on its bus, with the GPIO helper on the F4 layout
// (tests/stm32_f4_shim): the open, the configured registers, a write then
// read exchange with both timestamps, ADDR cleared in the documented order,
// a partial read, a write-only transfer, bus errors, a reply committed
// between exchanges, the 20 ms release and another target's traffic.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "stm32_f4_model/rules.hpp"
#include "stm32_device.h"
#include "stm32_gpio/gpio.hpp"
#include "stm32_i2c_slave/i2c_v1_bits.hpp"
#include "stm32_i2c_slave/i2c_v1_regs.hpp"
#include "stm32_i2c_slave/slave.hpp"

namespace f4_shim {
GPIO_TypeDef gpio[kPorts];
RCC_TypeDef rcc;
uint32_t primask = 0;
void disableIrq() { primask = 1; }
std::map<int, uint32_t> nvic_priority;
std::map<int, bool> nvic_enabled;
void nvicSetPriority(int irq, uint32_t priority) { nvic_priority[irq] = priority; }
void nvicEnable(int irq) { nvic_enabled[irq] = true; }
void nvicClearPending(int) {}
} // namespace f4_shim

namespace {

using namespace stm32_i2c_slave;
using namespace stm32_i2c_slave::bits;
using i2c_v1_shim::Reg;

constexpr uint8_t kAddress = 0x30;
constexpr size_t kTxCapacity = 16;
constexpr size_t kRxCapacity = 8;
constexpr uint8_t kSclPin = 10;

/// The peripheral as the driver sees it through its registers, and the bus
/// master on the other side.
struct Model {
    uint32_t cr1 = 0, cr2 = 0, oar1 = 0, oar2 = 0, ccr = 0, trise = 0, fltr = 0;
    uint32_t sr1 = 0, sr2 = 0;
    uint8_t rx_byte = 0;     ///< the byte the master wrote, read through DR
    bool dr_full = false;    ///< a byte the driver wrote waits in DR
    uint8_t dr = 0;
    bool shift_full = false; ///< the byte on its way out
    uint8_t shift = 0;
    bool sr1_read_with_addr = false;
    bool sr1_read = false;
    bool selected = false;   ///< the master addressed this target
    bool nacked = false;
    unsigned swrst = 0;
    std::vector<std::string> log;
    std::vector<uint8_t> got; ///< what the master read
};

Model m;
regs::Regs unit_regs;
int64_t now = 0;
unsigned requests_woken = 0;
std::array<uint8_t, kTxCapacity> tx0, tx1;
std::array<uint8_t, kRxCapacity> rx0, rx1;

const char *name(Reg r)
{
    switch (r) {
    case Reg::Cr1: return "CR1";
    case Reg::Cr2: return "CR2";
    case Reg::Oar1: return "OAR1";
    case Reg::Oar2: return "OAR2";
    case Reg::Dr: return "DR";
    case Reg::Sr1: return "SR1";
    case Reg::Sr2: return "SR2";
    case Reg::Ccr: return "CCR";
    case Reg::Trise: return "TRISE";
    case Reg::Fltr: return "FLTR";
    }
    return "?";
}

uintptr_t addressOf(volatile uint32_t &reg) { return reinterpret_cast<uintptr_t>(&reg); }

const UnitInfo &testUnit()
{
    static const UnitInfo unit{
        .unit = 2,
        .base = reinterpret_cast<uintptr_t>(&unit_regs),
        .rcc_enable = addressOf(f4_shim::rcc.APB1ENR),
        .rcc_reset = addressOf(f4_shim::rcc.APB1RSTR),
        .rcc_bit = RCC_APB1ENR_I2C2EN_Pos,
        .ev_irq = I2C2_EV_IRQn,
        .er_irq = I2C2_ER_IRQn,
    };
    return unit;
}

GPIO_TypeDef &portB() { return f4_shim::gpio[1]; }
uint32_t field(uint32_t reg, uint8_t pin, unsigned bits) { return (reg >> (bits * pin)) & ((1U << bits) - 1U); }

void setScl(bool high)
{
    portB().IDR = high ? (portB().IDR | (1U << kSclPin)) : (portB().IDR & ~(1U << kSclPin));
}

Config config()
{
    return Config{.unit = &testUnit(),
                  .scl = {1, kSclPin},
                  .sda = {1, 3},
                  .scl_af = 4,
                  .sda_af = 9,
                  .address = kAddress,
                  .pclk_hz = 48'000'000,
                  .tx = {std::span<uint8_t>(tx0), std::span<uint8_t>(tx1)},
                  .rx = {std::span<uint8_t>(rx0), std::span<uint8_t>(rx1)},
                  .now_us = [] { return now; },
                  .on_request = [](void *) { ++requests_woken; },
                  .ctx = nullptr};
}

struct Fixture {
    Fixture()
    {
        m = Model{};
        f4_shim::rcc = RCC_TypeDef{};
        std::fill(std::begin(f4_shim::gpio), std::end(f4_shim::gpio), GPIO_TypeDef{});
        f4_shim::nvic_priority.clear();
        f4_shim::nvic_enabled.clear();
        now = 0;
        requests_woken = 0;
        setScl(true);
        REQUIRE(slave.open(config()) == 0);
    }

    /// Run the interrupt the model's flags raise, if CR2 enables it.
    void interrupt()
    {
        const bool event = (m.sr1 & (kSr1Addr | kSr1Stopf | kSr1Btf)) != 0U ||
                           ((m.sr1 & (kSr1Rxne | kSr1Txe)) != 0U && (m.cr2 & kCr2Itbufen) != 0U);
        const bool error = (m.sr1 & (kSr1Berr | kSr1Arlo | kSr1Af | kSr1Ovr)) != 0U;
        if (error && (m.cr2 & kCr2Iterren) != 0U) {
            slave.onErrorInterrupt();
        } else if (event && (m.cr2 & kCr2Itevten) != 0U) {
            slave.onEventInterrupt();
        }
    }

    /// Interrupts until the flags they serve are gone (a few at most).
    void settle()
    {
        for (int i = 0; i < 4; ++i) {
            const uint32_t before = m.sr1;
            interrupt();
            if (m.sr1 == before) {
                break;
            }
        }
    }

    /// The master sends START (or a repeated START) and an address; true if
    /// this target acknowledged it.
    bool address(uint8_t addr, bool read)
    {
        m.sr2 |= kSr2Busy;
        const bool on = (m.cr1 & kCr1Pe) != 0U && (m.cr1 & kCr1Ack) != 0U;
        if (!on || ((m.oar1 >> kOar1AddPos) & 0x7FU) != addr) {
            m.selected = false;
            return false;
        }
        m.selected = true;
        m.nacked = false;
        m.sr2 = kSr2Busy | (read ? kSr2Tra : 0U);
        m.sr1 |= kSr1Addr;
        settle(); // ADDR; for a read also the TxE the first byte leaves
        return true;
    }

    void write(uint8_t byte)
    {
        m.rx_byte = byte;
        m.sr1 |= kSr1Rxne;
        settle();
    }

    /// The master clocks out one byte and ACKs (more wanted) or NACKs it.
    void read(bool ack)
    {
        REQUIRE(m.shift_full);
        m.got.push_back(m.shift);
        m.shift_full = false;
        if (!ack) {
            m.nacked = true;
            m.sr1 |= kSr1Af; // TxE stays as it was (RM0383: not set after a NACK)
            settle();
            return;
        }
        if (m.dr_full) {
            m.shift = m.dr;
            m.shift_full = true;
            m.dr_full = false;
            m.sr1 |= kSr1Txe;
        } else {
            m.sr1 |= kSr1Txe | kSr1Btf; // stretched until DR is written
        }
        settle();
    }

    void stop()
    {
        m.sr2 = 0;
        if (m.selected && !m.nacked) {
            m.sr1 |= kSr1Stopf;
            settle();
        }
        m.selected = false;
    }

    /// One exchange: the request at 25 µs a byte from `start`, the read of
    /// `read_bytes`, STOP.
    void exchange(const std::vector<uint8_t> &request, size_t read_bytes, int64_t start)
    {
        now = start;
        m.got.clear();
        REQUIRE(address(kAddress, false));
        for (uint8_t b : request) {
            now += 25;
            write(b);
        }
        now += 50;
        REQUIRE(address(kAddress, true));
        for (size_t i = 0; i < read_bytes; ++i) {
            read(i + 1 < read_bytes);
        }
        stop();
    }

    ~Fixture() { hw_rules::expectNone(); }

    void reply(std::initializer_list<uint8_t> bytes)
    {
        const std::span<uint8_t> buf = slave.beginReply();
        REQUIRE(buf.size() == kTxCapacity);
        const std::vector<uint8_t> v(bytes);
        fillTx(buf, v, 0);
        slave.commitReply(v.size());
    }

    uint32_t count(Counter c) const { return slave.counter(c).load(); }

    /// The next handed request's bytes (taken and released).
    std::vector<uint8_t> takenBytes()
    {
        Request request;
        REQUIRE(slave.takeRequest(request));
        std::vector<uint8_t> bytes(request.data.begin(), request.data.end());
        slave.releaseRequest();
        return bytes;
    }

    Slave slave;
};

} // namespace

namespace i2c_v1_shim {

namespace rules = f4_model::rules;

bool clocked()
{
    if ((f4_shim::rcc.APB1ENR & RCC_APB1ENR_I2C2EN) != 0U) { return true; }
    hw_rules::breach(rules::kClock, "I2C2 accessed with its clock off.");
    return false;
}

/// A register that RM0383 lets change only with PE=0.
void configure(uint32_t &stored, uint32_t value, Reg which)
{
    if ((m.cr1 & kCr1Pe) != 0U) {
        hw_rules::breach(rules::kI2cConfig, std::string(name(which)) + " written with PE=1.");
        return;
    }
    stored = value;
}

uint32_t read(Reg which)
{
    if (!clocked()) { return 0; }
    m.log.push_back(std::string("r ") + name(which));
    switch (which) {
    case Reg::Cr1: return m.cr1;
    case Reg::Cr2: return m.cr2;
    case Reg::Oar1: return m.oar1;
    case Reg::Oar2: return m.oar2;
    case Reg::Ccr: return m.ccr;
    case Reg::Trise: return m.trise;
    case Reg::Fltr: return m.fltr;
    case Reg::Sr1:
        m.sr1_read = true;
        m.sr1_read_with_addr = (m.sr1 & kSr1Addr) != 0U;
        return m.sr1;
    case Reg::Sr2:
        if (!m.sr1_read_with_addr && (m.sr1 & kSr1Stopf) != 0U) { hw_rules::breach(rules::kI2cSr2, "STOPF is set."); }
        if (m.sr1_read_with_addr) {
            m.sr1 &= ~kSr1Addr;
            m.sr1_read_with_addr = false;
        }
        return m.sr2;
    case Reg::Dr:
        m.sr1 &= ~(kSr1Rxne | kSr1Btf);
        return m.rx_byte;
    }
    return 0;
}

void write(Reg which, uint32_t value)
{
    if (!clocked()) { return; }
    m.log.push_back(std::string("w ") + name(which));
    switch (which) {
    case Reg::Cr1:
        if (m.sr1_read && (m.sr1 & kSr1Stopf) != 0U) {
            m.sr1 &= ~kSr1Stopf;
        }
        if ((value & kCr1Swrst) != 0U) {
            ++m.swrst;
            const uint32_t busy = m.sr2 & kSr2Busy; // BUSY follows the lines even in reset
            const unsigned swrst = m.swrst;
            const auto log = m.log;
            const auto got = m.got;
            m = Model{};
            m.sr2 = busy;
            m.swrst = swrst;
            m.log = log;
            m.got = got;
            m.cr1 = kCr1Swrst;
            return;
        }
        m.cr1 = (value & kCr1Pe) != 0U ? value : value & ~kCr1Ack;
        return;
    case Reg::Cr2: m.cr2 = value; return;
    case Reg::Oar1: m.oar1 = value; return;
    case Reg::Oar2: m.oar2 = value; return;
    case Reg::Ccr: configure(m.ccr, value, which); return;
    case Reg::Trise: configure(m.trise, value, which); return;
    case Reg::Fltr: configure(m.fltr, value, which); return;
    case Reg::Sr1: m.sr1 &= value | ~kSr1ClearableMask; return; // rc_w0
    case Reg::Sr2: return;
    case Reg::Dr:
        if (!m.shift_full) {
            m.shift = static_cast<uint8_t>(value); // straight into the shift register: TxE stays set
            m.shift_full = true;
            m.sr1 |= kSr1Txe;
        } else {
            m.dr = static_cast<uint8_t>(value);
            m.dr_full = true;
            m.sr1 &= ~(kSr1Txe | kSr1Btf);
        }
        return;
    }
}

} // namespace i2c_v1_shim

TEST_CASE("i2c slave open: clock, reset, open-drain AF pins, interrupt priorities; off until a reply")
{
    Fixture fx;
    CHECK((f4_shim::rcc.APB1ENR & RCC_APB1ENR_I2C2EN) != 0U);
    CHECK((f4_shim::rcc.APB1RSTR & RCC_APB1RSTR_I2C2RST) == 0U); // pulsed
    for (uint8_t pin : {kSclPin, uint8_t{3}}) {
        CHECK(field(portB().MODER, pin, 2) == 2U); // AF
        CHECK(((portB().OTYPER >> pin) & 1U) == 1U); // open-drain
        CHECK(field(portB().PUPDR, pin, 2) == 0U);
    }
    CHECK(((portB().AFR[1] >> (4U * (kSclPin - 8U))) & 0xFU) == 4U);
    CHECK(((portB().AFR[0] >> (4U * 3U)) & 0xFU) == 9U);
    CHECK(f4_shim::nvic_priority[I2C2_EV_IRQn] == kIrqPriority);
    CHECK(f4_shim::nvic_priority[I2C2_ER_IRQn] == kIrqPriority);
    CHECK(kIrqPriority == 5U); // configMAX_SYSCALL_INTERRUPT_PRIORITY
    CHECK(f4_shim::nvic_enabled[I2C2_EV_IRQn]);
    CHECK(f4_shim::nvic_enabled[I2C2_ER_IRQn]);
    CHECK(!fx.slave.enabled());
    CHECK((m.cr1 & kCr1Pe) == 0U);
    CHECK(!fx.address(kAddress, false)); // not acknowledged before the first reply
    CHECK(f4_shim::primask == 0U);

    Slave twice;
    REQUIRE(twice.open(config()) == 0);
    CHECK(twice.open(config()) == kErrBusy);
}

TEST_CASE("i2c slave open refuses a bad address, clock, pins or buffers")
{
    Fixture fx;
    auto refused = [](auto change) {
        Config c = config();
        change(c);
        Slave s;
        return s.open(c) == kErrInvalidArg;
    };
    CHECK(refused([](Config &c) { c.address = 0x07; }));
    CHECK(refused([](Config &c) { c.address = 0x78; }));
    CHECK(refused([](Config &c) { c.pclk_hz = 3'000'000; })); // under Fast mode's 4 MHz
    CHECK(refused([](Config &c) { c.pclk_hz = 51'000'000; }));
    CHECK(refused([](Config &c) { c.scl = {}; }));
    CHECK(refused([](Config &c) { c.sda_af = 16; }));
    CHECK(refused([](Config &c) { c.tx[1] = std::span<uint8_t>(tx1).first(8); }));
    CHECK(refused([](Config &c) { c.rx[0] = {}; }));
    CHECK(refused([](Config &c) { c.unit = nullptr; }));
    CHECK(refused([](Config &c) { c.now_us = nullptr; }));
}

TEST_CASE("i2c slave first reply: the configured registers")
{
    Fixture fx;
    fx.reply({1, 2, 3});
    CHECK(fx.slave.enabled());
    CHECK(m.cr2 == (48U | kCr2Iterren | kCr2Itevten | kCr2Itbufen));
    CHECK(m.oar1 == (kOar1Bit14 | (uint32_t{kAddress} << 1U)));
    CHECK(m.oar2 == 0U);
    CHECK(m.fltr == kDigitalFilter);
    CHECK((m.fltr & kFltrAnoff) == 0U); // the analog filter stays on
    CHECK(m.cr1 == (kCr1Pe | kCr1Ack));
    CHECK((m.cr1 & (kCr1Nostretch | kCr1Engc)) == 0U); // aux_controller/D-18: stretching on, no general call
    CHECK(m.swrst == 0U);
    CHECK(fx.count(Counter::Resets) == 0U);
    // The filter is written before PE (RM0383 §18.6.10).
    const auto fltr = std::find(m.log.begin(), m.log.end(), "w FLTR");
    const auto cr1 = std::find(m.log.begin(), m.log.end(), "w CR1");
    CHECK(fltr < cr1);
}

TEST_CASE("i2c slave exchange: the request with both timestamps, the reply then zeros, a reset at the NACK")
{
    Fixture fx;
    fx.reply({0xA1, 0xA2, 0xA3, 0xA4});
    fx.exchange({0x10, 0x11, 0x12}, 6, 1000);
    // Sent: the reply, then zeros past it.
    CHECK(m.got == std::vector<uint8_t>{0xA1, 0xA2, 0xA3, 0xA4, 0x00, 0x00});
    CHECK(requests_woken == 1U);
    CHECK(fx.count(Counter::Requests) == 1U);
    CHECK(fx.count(Counter::Partial) == 0U);
    CHECK(fx.count(Counter::Resets) == 1U); // at the NACK (AF): no STOPF follows it
    CHECK(m.swrst == 1U);
    CHECK(m.cr1 == (kCr1Pe | kCr1Ack)); // configured again after the reset
    CHECK(m.cr2 == (48U | kCr2Iterren | kCr2Itevten | kCr2Itbufen));
    CHECK(m.oar1 == (kOar1Bit14 | (uint32_t{kAddress} << 1U)));

    Request req;
    REQUIRE(fx.slave.takeRequest(req));
    CHECK(std::vector<uint8_t>(req.data.begin(), req.data.end()) == std::vector<uint8_t>{0x10, 0x11, 0x12});
    CHECK(req.have_first_byte);
    CHECK(req.first_byte_us == 1025);
    CHECK(req.match_us == 1125);
    Request again;
    CHECK(!fx.slave.takeRequest(again)); // one at a time
    fx.slave.releaseRequest();
    CHECK(!fx.slave.takeRequest(again));
    CHECK(f4_shim::primask == 0U);
}

TEST_CASE("i2c slave ADDR: SR1 then SR2, then the first byte into DR")
{
    Fixture fx;
    fx.reply({0x55});
    REQUIRE(fx.address(kAddress, false));
    fx.write(0x01);
    m.log.clear();
    REQUIRE(fx.address(kAddress, true));
    REQUIRE(m.log.size() >= 3U);
    CHECK(m.log[0] == "r SR1");
    const auto sr2 = std::find(m.log.begin(), m.log.end(), "r SR2");
    const auto dr = std::find(m.log.begin(), m.log.end(), "w DR");
    REQUIRE(sr2 != m.log.end());
    REQUIRE(dr != m.log.end());
    CHECK(sr2 < dr);
    CHECK(std::find(m.log.begin(), sr2, "r SR1") != sr2); // an SR1 read before it
    CHECK((m.sr1 & kSr1Addr) == 0U);
    CHECK(m.shift == 0x55);
}

TEST_CASE("i2c slave partial read: reset at the early NACK, the next read starts at the new reply's first byte")
{
    Fixture fx;
    fx.reply({1, 2, 3, 4, 5});
    fx.exchange({0x20}, 2, 0);
    CHECK(m.got == std::vector<uint8_t>{1, 2});
    CHECK(fx.count(Counter::Partial) == 1U);
    CHECK(fx.count(Counter::Resets) == 1U);
    CHECK(fx.takenBytes() == std::vector<uint8_t>{0x20});

    fx.reply({9, 8, 7});
    fx.exchange({0x21}, 3, 1000);
    CHECK(m.got == std::vector<uint8_t>{9, 8, 7});
    CHECK(fx.count(Counter::Partial) == 1U);
    CHECK(fx.count(Counter::Resets) == 2U);

    // With no newer reply, a cut read's reply goes out again from its start.
    fx.exchange({0x22}, 1, 2000);
    CHECK(m.got == std::vector<uint8_t>{9});
    CHECK(fx.count(Counter::Partial) == 2U);
    fx.exchange({0x23}, 3, 3000);
    CHECK(m.got == std::vector<uint8_t>{9, 8, 7});
}

TEST_CASE("i2c slave write-only transfer: reset at STOPF, nothing handed, the reply kept")
{
    Fixture fx;
    fx.reply({0x31, 0x32});
    REQUIRE(fx.address(kAddress, false));
    fx.write(0x40);
    fx.write(0x41);
    fx.stop();
    CHECK(fx.count(Counter::Resets) == 1U);
    CHECK((m.sr1 & kSr1Stopf) == 0U);
    CHECK(fx.count(Counter::Requests) == 0U);
    CHECK(fx.count(Counter::Partial) == 0U);
    Request req;
    CHECK(!fx.slave.takeRequest(req));

    fx.exchange({0x42}, 2, 500);
    CHECK(m.got == std::vector<uint8_t>{0x31, 0x32});
    CHECK(fx.takenBytes() == std::vector<uint8_t>{0x42}); // the write-only bytes are gone
}

TEST_CASE("i2c slave bus errors on its transfer: counted, reset and recovered")
{
    Fixture fx;
    fx.reply({0x61, 0x62});
    for (uint32_t flag : {kSr1Berr, kSr1Arlo, kSr1Ovr}) {
        CAPTURE(flag);
        REQUIRE(fx.address(kAddress, false));
        fx.write(0x01);
        m.sr1 |= flag;
        fx.settle();
        CHECK((m.sr1 & flag) == 0U);
        fx.stop();
    }
    CHECK(fx.count(Counter::Berr) == 1U);
    CHECK(fx.count(Counter::Arlo) == 1U);
    CHECK(fx.count(Counter::Ovr) == 1U);
    CHECK(fx.count(Counter::Resets) == 3U);
    CHECK(fx.count(Counter::Requests) == 0U);

    // A fault in the read phase is a cut read too.
    REQUIRE(fx.address(kAddress, false));
    fx.write(0x02);
    REQUIRE(fx.address(kAddress, true));
    m.sr1 |= kSr1Berr;
    fx.settle();
    CHECK(fx.count(Counter::Partial) == 1U);
    CHECK(fx.count(Counter::Resets) == 4U);

    fx.exchange({0x03}, 2, 1000);
    CHECK(m.got == std::vector<uint8_t>{0x61, 0x62});
}

TEST_CASE("i2c slave reply committed between exchanges goes out next; the newest wins")
{
    Fixture fx;
    fx.reply({0x01});
    fx.exchange({0xF0}, 1, 0);
    CHECK(m.got == std::vector<uint8_t>{0x01});
    CHECK(fx.takenBytes() == std::vector<uint8_t>{0xF0});
    fx.reply({0x02});
    fx.reply({0x03}); // replaces the ready 0x02
    fx.exchange({0xF1}, 1, 1000);
    CHECK(m.got == std::vector<uint8_t>{0x03});
    fx.exchange({0xF2}, 1, 2000);
    CHECK(m.got == std::vector<uint8_t>{0x03}); // nothing newer: again
}

TEST_CASE("i2c slave request too long or not taken: rx_overflow and rx_overrun")
{
    Fixture fx;
    fx.reply({0x01});
    fx.exchange({1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, 1, 0);
    CHECK(fx.count(Counter::RxOverflow) == 2U);
    fx.exchange({0x11}, 1, 1000); // the first not taken yet: replaced
    CHECK(fx.count(Counter::RxOverrun) == 1U);
    CHECK(fx.takenBytes() == std::vector<uint8_t>{0x11});
}

TEST_CASE("i2c slave stuck bus: released after 20 ms of BUSY with no progress, not at 19 ms or with bytes moving")
{
    Fixture fx;
    fx.reply({0x01});
    CHECK(!fx.slave.checkBus(0)); // idle
    m.sr2 = kSr2Busy;             // held: a START with no STOP, no byte for us
    CHECK(!fx.slave.checkBus(1000));
    CHECK(!fx.slave.checkBus(1000 + kReleaseUs - 1));
    CHECK(fx.count(Counter::BusRelease) == 0U);
    CHECK(fx.slave.checkBus(1000 + kReleaseUs));
    CHECK(fx.count(Counter::BusRelease) == 1U);
    CHECK(m.swrst == 1U);
    CHECK(m.cr1 == (kCr1Pe | kCr1Ack));

    // Bytes still moving: no release however long BUSY lasts.
    int64_t t = 100'000;
    CHECK(!fx.slave.checkBus(t));
    REQUIRE(fx.address(kAddress, false));
    for (int i = 0; i < 6; ++i) {
        t += kReleaseUs / 2;
        fx.write(static_cast<uint8_t>(i));
        CHECK(!fx.slave.checkBus(t));
    }
    CHECK(fx.count(Counter::BusRelease) == 1U);
    fx.stop();

    // SCL held low with BUSY clear (the lines read through GPIO).
    m.sr2 = 0;
    setScl(false);
    t = 500'000;
    CHECK(!fx.slave.checkBus(t));
    CHECK(!fx.slave.checkBus(t + kReleaseUs - 1));
    CHECK(fx.slave.checkBus(t + kReleaseUs));
    CHECK(fx.count(Counter::BusRelease) == 2U);
    setScl(true);
    CHECK(!fx.slave.checkBus(t + 3 * kReleaseUs));
    CHECK(f4_shim::primask == 0U);
}

TEST_CASE("i2c slave stuck bus mid-read: released and counted as a partial read")
{
    // After one byte the next is in the shift register and DR holds the one
    // after: with a two-byte reply that is the reply's last byte, still cut.
    for (const bool two_bytes : {false, true}) {
        CAPTURE(two_bytes);
        Fixture fx;
        if (two_bytes) {
            fx.reply({1, 2});
        } else {
            fx.reply({1, 2, 3, 4});
        }
        REQUIRE(fx.address(kAddress, false));
        fx.write(0x05);
        REQUIRE(fx.address(kAddress, true));
        fx.read(true); // one byte, then the master holds SCL
        setScl(false);
        CHECK(!fx.slave.checkBus(0));
        CHECK(fx.slave.checkBus(kReleaseUs));
        CHECK(fx.count(Counter::Partial) == 1U);
        setScl(true);
    }
}

TEST_CASE("i2c slave another target's traffic touches nothing")
{
    Fixture fx;
    fx.reply({0x01});
    const auto before = m.log.size();
    CHECK(!fx.address(0x28, false));
    CHECK(!fx.address(0x28, true));
    m.sr2 = 0; // its STOP: no STOPF for a transfer that never selected us
    CHECK(m.log.size() == before);
    CHECK(fx.count(Counter::Resets) == 0U);
    // A bus error during it: counted, nothing reset.
    m.sr1 |= kSr1Berr;
    fx.settle();
    CHECK(fx.count(Counter::Berr) == 1U);
    CHECK(fx.count(Counter::Resets) == 0U);
    CHECK(m.swrst == 0U);
    // And our next exchange is untouched.
    fx.exchange({0x01}, 1, 0);
    CHECK(m.got == std::vector<uint8_t>{0x01});
    CHECK(fx.count(Counter::Requests) == 1U);
}

TEST_CASE("i2c slave rules: the clock, the filter with PE=0, and SR2 only with ADDR or without STOPF")
{
    namespace rules = f4_model::rules;
    Fixture fx;
    fx.reply({0x01}); // configured, PE=1
    const uint32_t filter = m.fltr;
    unit_regs.FLTR = 3;
    CHECK(hw_rules::take(rules::kI2cConfig));
    CHECK(m.fltr == filter);
    unit_regs.CCR = 40;
    CHECK(hw_rules::take(rules::kI2cConfig));
    unit_regs.TRISE = 9;
    CHECK(hw_rules::take(rules::kI2cConfig));
    unit_regs.CR1 = 0;
    unit_regs.FLTR = 3;
    CHECK(m.fltr == 3U);

    m.sr1 = kSr1Stopf;
    (void)static_cast<uint32_t>(unit_regs.SR2);
    CHECK(hw_rules::take(rules::kI2cSr2));
    m.sr1 = kSr1Stopf | kSr1Addr;
    (void)static_cast<uint32_t>(unit_regs.SR1);
    (void)static_cast<uint32_t>(unit_regs.SR2);
    CHECK_FALSE(hw_rules::take(rules::kI2cSr2));

    const uint32_t clocks = f4_shim::rcc.APB1ENR;
    f4_shim::rcc.APB1ENR = 0;
    unit_regs.CR1 = 1;
    CHECK(hw_rules::take(rules::kClock));
    CHECK(m.cr1 == 0U);
    f4_shim::rcc.APB1ENR = clocks;
}
