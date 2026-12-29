// The STM32 SPI v1 slave (spi_v1_slave, aux_controller/D-15) on the F4 register layout
// (tests/stm32_f4_model: ST's stm32f411xe.h, with an SPI and a DMA that hold the driver to RM0383): the
// armed registers, the rise that resets SPI2 and re-arms with the newest
// reply, NDTR to the received length, a fall with nothing armed, DMA and SPI
// errors counted and recovered, and an unread frame replaced.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>

#include "rules.hpp"
#include "stm32_device.h"
#include "stm32_gpio/gpio.hpp"
#include "stm32_spi_slave/slave.hpp"

namespace f4_shim {
GPIO_TypeDef gpio[kPorts];
RCC_TypeDef rcc;
uint32_t primask = 0;
unsigned masked_sections = 0;
void disableIrq()
{
    if (primask == 0) { ++masked_sections; }
    primask = 1;
}
std::map<int, uint32_t> nvic_priority;
std::map<int, bool> nvic_enabled;
void nvicSetPriority(int irq, uint32_t priority) { nvic_priority[irq] = priority; }
void (*on_enable)(int irq) = nullptr; ///< runs as the interrupt is enabled (one pending then runs at once)
void nvicEnable(int irq)
{
    nvic_enabled[irq] = true;
    if (on_enable != nullptr) {
        on_enable(irq);
    }
}
void nvicClearPending(int) {}
} // namespace f4_shim

namespace {

using namespace stm32_spi_slave;

SPI_TypeDef &spi = f4_model::chip.spi[1];
f4_model::DmaBlock &dma = f4_model::chip.dma[0];
EXTI_TypeDef exti;
SYSCFG_TypeDef syscfg;
int64_t now = 0;
unsigned frames_woken = 0;

constexpr int kExtiIrq = 40;
constexpr uint8_t kRx = 3;
constexpr uint8_t kTx = 4;
constexpr size_t kCapacity = 32;

std::array<uint8_t, kCapacity> tx0, tx1, rx0, rx1;

uintptr_t addressOf(volatile uint32_t &reg) { return reinterpret_cast<uintptr_t>(&reg); }
uint32_t addr32(const volatile void *p) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p)); }

const UnitInfo &testUnit()
{
    static const UnitInfo unit{
        .unit = 2,
        .spi = reinterpret_cast<uintptr_t>(&spi),
        .dma = reinterpret_cast<uintptr_t>(&dma),
        .rx_stream = kRx,
        .tx_stream = kTx,
        .channel = 0,
        .rcc_enable = addressOf(f4_shim::rcc.APB1ENR),
        .rcc_reset = addressOf(f4_shim::rcc.APB1RSTR),
        .rcc_bit = RCC_APB1ENR_SPI2EN_Pos,
        .rcc_dma_enable = addressOf(f4_shim::rcc.AHB1ENR),
        .rcc_dma_bit = RCC_AHB1ENR_DMA1EN_Pos,
        .spi_irq = SPI2_IRQn,
        .rx_irq = DMA1_Stream3_IRQn,
        .tx_irq = DMA1_Stream4_IRQn,
        .exti = reinterpret_cast<uintptr_t>(&exti),
        .syscfg = reinterpret_cast<uintptr_t>(&syscfg),
        .rcc_syscfg_enable = addressOf(f4_shim::rcc.APB2ENR),
        .rcc_syscfg_bit = RCC_APB2ENR_SYSCFGEN_Pos,
    };
    return unit;
}

template <typename T> void clear(T &regs) { std::memset(const_cast<void *>(static_cast<const volatile void *>(&regs)), 0, sizeof regs); }

/// The test buffer a stream's M0AR points at (its low 32 bits, as the register holds).
uint8_t *bufferAt(uint32_t m0ar)
{
    for (auto *b : {&tx0, &tx1, &rx0, &rx1}) {
        if (addr32(b->data()) == m0ar) {
            return b->data();
        }
    }
    FAIL("M0AR points at no test buffer");
    return nullptr;
}

GPIO_TypeDef &portB() { return f4_shim::gpio[1]; }
DMA_Stream_TypeDef &rxStream() { return dma.streams[kRx]; }
DMA_Stream_TypeDef &txStream() { return dma.streams[kTx]; }
uint32_t field(uint32_t reg, uint8_t pin, unsigned bits) { return (reg >> (bits * pin)) & ((1U << bits) - 1U); }

void setNss(bool high)
{
    if (high) {
        portB().IDR = portB().IDR | (1U << 12);
    } else {
        portB().IDR = portB().IDR & ~(1U << 12);
    }
}

Config config()
{
    Config c;
    c.unit = &testUnit();
    c.nss = {1, 12};
    c.sck = {1, 13};
    c.miso = {1, 14};
    c.mosi = {1, 15};
    c.af = 5;
    c.mode = 0;
    c.tx = {std::span<uint8_t>(tx0), std::span<uint8_t>(tx1)};
    c.rx = {std::span<uint8_t>(rx0), std::span<uint8_t>(rx1)};
    c.now_us = [] { return now; };
    c.on_frame = [](void *) { ++frames_woken; };
    return c;
}

struct Fixture {
    f4_model::Session session;
    Fixture()
    {
        clear(exti);
        clear(syscfg);
        clear(f4_shim::rcc);
        for (auto &g : f4_shim::gpio) { clear(g); }
        f4_shim::nvic_priority.clear();
        f4_shim::nvic_enabled.clear();
        now = 0;
        frames_woken = 0;
        setNss(true);
        REQUIRE(slave.open(config()) == 0);
        exti.PR = 0; // write-1-to-clear on the chip; the model keeps plain memory
    }

    /// The NSS interrupt, and its write that cleared EXTI PR.
    void nss()
    {
        slave.onNssInterrupt();
        exti.PR = 0;
    }

    /// Write a reply of `fill` bytes (pattern `value`) and commit `length`.
    void reply(uint8_t value, size_t length)
    {
        const std::span<uint8_t> buf = slave.beginReply();
        REQUIRE(buf.size() == kCapacity);
        std::memset(buf.data(), value, buf.size());
        slave.commitReply(length);
    }

    /// One exchange of `bytes` clocked: NSS falls, the DMA moves, NSS rises.
    void exchange(uint16_t bytes, int64_t start, int64_t end)
    {
        now = start;
        setNss(false);
        nss();
        rxStream().NDTR.value -= bytes;
        now = end;
        setNss(true);
        nss();
    }

    Slave slave;
};

} // namespace

// The driver's interrupt numbers for EXTI lines (the F411 file isn't linked).
namespace stm32_spi_slave {
int16_t extiIrq(uint8_t line) noexcept { return line >= 10 ? static_cast<int16_t>(kExtiIrq) : static_cast<int16_t>(-1); }
const UnitInfo *findUnit(uint8_t) noexcept { return nullptr; }
} // namespace stm32_spi_slave

TEST_CASE("spi slave open: clocks, pins, EXTI on both edges and interrupt priorities; nothing armed")
{
    Fixture fx;
    CHECK((f4_shim::rcc.APB1ENR & RCC_APB1ENR_SPI2EN) != 0U);
    CHECK((f4_shim::rcc.AHB1ENR & RCC_AHB1ENR_DMA1EN) != 0U);
    CHECK((f4_shim::rcc.APB2ENR & RCC_APB2ENR_SYSCFGEN) != 0U);
    CHECK((f4_shim::rcc.APB1RSTR & RCC_APB1RSTR_SPI2RST) == 0U); // the reset pulse ended
    for (uint8_t pin = 12; pin <= 15; ++pin) {
        CAPTURE(pin);
        CHECK(field(portB().MODER, pin, 2) == 2U); // alternate function
        CHECK(field(portB().AFR[1], static_cast<uint8_t>(pin - 8), 4) == 5U);
    }
    CHECK(field(portB().PUPDR, 12, 2) == 1U); // NSS pulled up
    CHECK(field(portB().PUPDR, 13, 2) == 0U);
    CHECK(field(portB().OSPEEDR, 14, 2) == 1U); // MISO medium speed
    CHECK(((syscfg.EXTICR[3] >> 0) & 0xFU) == 1U); // line 12 on port B
    CHECK((exti.RTSR & (1U << 12)) != 0U);
    CHECK((exti.FTSR & (1U << 12)) != 0U);
    CHECK((exti.IMR & (1U << 12)) != 0U);
    CHECK(f4_shim::nvic_priority[kExtiIrq] == kNssIrqPriority);
    CHECK(f4_shim::nvic_priority[DMA1_Stream3_IRQn] == kErrorIrqPriority);
    CHECK(f4_shim::nvic_priority[DMA1_Stream4_IRQn] == kErrorIrqPriority);
    CHECK(f4_shim::nvic_priority[SPI2_IRQn] == kErrorIrqPriority);
    CHECK(f4_shim::nvic_enabled[kExtiIrq]);
    CHECK_FALSE(fx.slave.armed());
    CHECK((spi.CR1.value & SPI_CR1_SPE) == 0U);
    CHECK(fx.slave.open(config()) == kErrBusy);
}

namespace {
Slave *g_opening = nullptr;
bool g_served_open = false;
} // namespace

TEST_CASE("spi slave open: an NSS edge pending as its interrupt is enabled is served, not re-entered")
{
    // The edge came after open() cleared PR: the handler runs as soon as the
    // line is enabled and must clear PR, or it would re-enter forever.
    Fixture fx;
    Slave other;
    g_opening = &other;
    g_served_open = false;
    f4_shim::on_enable = [](int irq) {
        if (irq == kExtiIrq) {
            exti.PR = 0;
            g_opening->onNssInterrupt();
            g_served_open = (exti.PR & (1U << 12)) != 0U; // the handler's clearing write
        }
    };
    const int err = other.open(config());
    f4_shim::on_enable = nullptr;
    REQUIRE(err == 0);
    CHECK(g_served_open);
}

TEST_CASE("spi slave open: bad arguments are refused")
{
    Slave s;
    Config c = config();
    c.unit = nullptr;
    CHECK(s.open(c) == kErrInvalidArg);
    c = config();
    c.mode = 4;
    CHECK(s.open(c) == kErrInvalidArg);
    c = config();
    c.tx[1] = std::span<uint8_t>(tx1).first(16); // capacities differ
    CHECK(s.open(c) == kErrInvalidArg);
    c = config();
    c.rx[0] = std::span<uint8_t>(rx0).first(30); // not a multiple of 4
    c.rx[1] = std::span<uint8_t>(rx1).first(30);
    c.tx[0] = std::span<uint8_t>(tx0).first(30);
    c.tx[1] = std::span<uint8_t>(tx1).first(30);
    CHECK(s.open(c) == kErrInvalidArg);
}

TEST_CASE("spi slave arm: the first reply arms SPI2 and both streams")
{
    Fixture fx;
    fx.reply(0xA5, 16);
    REQUIRE(fx.slave.armed());
    // Slave, 8-bit, hardware NSS, mode 0, enabled.
    CHECK(spi.CR1.value == SPI_CR1_SPE);
    CHECK((spi.CR1.value & (SPI_CR1_MSTR | SPI_CR1_SSM | SPI_CR1_DFF)) == 0U);
    CHECK(spi.CR2.value == (SPI_CR2_RXDMAEN | SPI_CR2_TXDMAEN | SPI_CR2_ERRIE));
    const uint32_t common = DMA_SxCR_PL | DMA_SxCR_MINC | DMA_SxCR_TEIE | DMA_SxCR_DMEIE | DMA_SxCR_EN;
    CHECK(rxStream().CR.value == common); // channel 0, peripheral to memory
    CHECK(txStream().CR.value == (common | DMA_SxCR_DIR_0));
    CHECK(rxStream().NDTR.value == 16U);
    CHECK(txStream().NDTR.value == 16U);
    CHECK(rxStream().PAR.value == addr32(&spi.DR));
    CHECK(txStream().PAR.value == addr32(&spi.DR));
    const uint32_t tx_buf = txStream().M0AR.value;
    CHECK((tx_buf == addr32(tx0.data()) || tx_buf == addr32(tx1.data())));
    CHECK((rxStream().M0AR.value == addr32(rx0.data()) || rxStream().M0AR.value == addr32(rx1.data())));
    CHECK(rxStream().FCR.value == 0U); // direct mode

    // Mode 3: CPOL and CPHA.
    Fixture fy;
    Slave s3;
    Config c = config();
    c.mode = 3;
    REQUIRE(s3.open(c) == 0);
    const std::span<uint8_t> buf = s3.beginReply();
    REQUIRE_FALSE(buf.empty());
    s3.commitReply(16);
    CHECK(spi.CR1.value == (SPI_CR1_SPE | SPI_CR1_CPOL | SPI_CR1_CPHA));
}

TEST_CASE("spi slave rise: NDTR gives the length, SPI2 resets, the newest reply is armed")
{
    Fixture fx;
    fx.reply(0x11, 16);
    const uint32_t first_tx = txStream().M0AR.value;
    // A newer reply while nothing is clocked is swapped in at once (aux_controller/D-15):
    // SPI2 reset and re-armed with it, the same RX buffer.
    const uint32_t first_rx = rxStream().M0AR.value;
    fx.reply(0x22, 20);
    CHECK(txStream().M0AR.value != first_tx);
    CHECK(rxStream().M0AR.value == first_rx);
    CHECK(fx.slave.spiResets() == 1U);
    CHECK(fx.slave.counter(Counter::NotArmed) == 0U);
    // Committed during an exchange, a reply waits for its end.
    const uint32_t second_tx = txStream().M0AR.value;
    now = 900;
    setNss(false);
    fx.nss();
    fx.reply(0x33, 20);
    CHECK(txStream().M0AR.value == second_tx);
    setNss(true);
    fx.nss(); // nothing clocked: an empty exchange, re-armed with 0x33
    CHECK(txStream().M0AR.value == first_tx);
    CHECK(fx.slave.spiResets() == 2U);
    fx.reply(0x22, 20);
    CHECK(txStream().M0AR.value == second_tx);
    CHECK(fx.slave.spiResets() == 3U);

    fx.exchange(13, 1000, 1015);
    CHECK(fx.slave.spiResets() == 4U);
    CHECK((f4_shim::rcc.APB1RSTR & RCC_APB1RSTR_SPI2RST) == 0U);
    CHECK(fx.slave.counter(Counter::Transfers) == 1U);
    CHECK(fx.slave.counter(Counter::NssFalls) == 2U); // with the empty exchange at 900
    CHECK(frames_woken == 1U);
    // Re-armed with the newest reply again (nothing newer) and its length.
    REQUIRE(fx.slave.armed());
    CHECK(txStream().M0AR.value == second_tx);
    CHECK(txStream().NDTR.value == 20U);
    CHECK(rxStream().NDTR.value == 20U);
    CHECK((spi.CR1.value & SPI_CR1_SPE) != 0U);

    Frame frame;
    REQUIRE(fx.slave.takeFrame(frame));
    CHECK(frame.data.size() == 13U);
    CHECK(frame.end_us == 1015);
    CHECK(frame.data.data() != reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(rxStream().M0AR.value)));
    fx.slave.releaseFrame();

    std::array<int64_t, kFallRing> falls{};
    CHECK(fx.slave.copyFalls(falls) == 2U);
    CHECK(falls[0] == 900);
    CHECK(falls[1] == 1000);

    // With no newer reply, the same one goes out again.
    fx.exchange(20, 2000, 2020);
    CHECK(txStream().M0AR.value == second_tx);
    CHECK(fx.slave.spiResets() == 5U);
}

TEST_CASE("spi slave: each reply goes out in the exchange after the request it answers")
{
    // The link task's order (SpiTransport::service()): the rise hands the
    // frame and re-arms with the reply it has, then the task takes the
    // frame and commits the reply to it. That reply must go out in the next
    // exchange, so a reply echoes the previous request's SEQ (aux-link.md).
    Fixture fx;
    fx.reply(0x00, 16); // the first reply, before any request
    for (uint8_t seq = 1; seq <= 4; ++seq) {
        CAPTURE(seq);
        CHECK(bufferAt(txStream().M0AR.value)[0] == static_cast<uint8_t>(seq - 1U)); // answers the previous request
        // The master's request: its SEQ in byte 0.
        bufferAt(rxStream().M0AR.value)[0] = seq;
        fx.exchange(16, seq * 1000, seq * 1000 + 16);
        Frame frame;
        REQUIRE(fx.slave.takeFrame(frame));
        const uint8_t request_seq = frame.data[0];
        fx.slave.releaseFrame();
        fx.reply(request_seq, 16);
    }
    CHECK(fx.slave.counter(Counter::NotArmed) == 0U);
    CHECK(fx.slave.counter(Counter::Transfers) == 4U);
}

TEST_CASE("spi slave: a reply is not swapped in over a pending edge or clocked bytes")
{
    Fixture fx;
    fx.reply(0x11, 16);
    const uint32_t first_tx = txStream().M0AR.value;
    // An edge whose interrupt hasn't run (PR set): its rise arms the new reply.
    exti.PR = 1U << 12;
    fx.reply(0x22, 16);
    CHECK(txStream().M0AR.value == first_tx);
    CHECK(fx.slave.spiResets() == 0U);
    now = 100;
    rxStream().NDTR.value -= 8U;
    fx.nss(); // a short frame: both edges before the interrupt
    CHECK(fx.slave.counter(Counter::Transfers) == 1U);
    CHECK(txStream().M0AR.value != first_tx);
    const uint32_t second_tx = txStream().M0AR.value;
    // Bytes clocked but no edge seen yet: left to that exchange's rise too.
    rxStream().NDTR.value -= 4U;
    fx.reply(0x33, 16);
    CHECK(txStream().M0AR.value == second_tx);
    CHECK(fx.slave.spiResets() == 1U);
}

TEST_CASE("spi slave: a fall with nothing armed counts not_armed and loses that frame")
{
    Fixture fx;
    // No reply yet: the master clocks anyway.
    fx.exchange(0, 100, 110);
    CHECK(fx.slave.counter(Counter::NotArmed) == 1U);
    CHECK(fx.slave.counter(Counter::NssFalls) == 1U);
    CHECK(fx.slave.counter(Counter::Transfers) == 0U);
    CHECK(frames_woken == 0U);

    // A reply committed while NSS is low doesn't arm mid-frame.
    fx.reply(0x33, 16);
    CHECK(fx.slave.armed());
    now = 200;
    setNss(false);
    fx.nss();
    setNss(true);
    Fixture fz;
    now = 300;
    setNss(false);
    fz.nss(); // falls before any reply
    fz.reply(0x44, 16);
    CHECK_FALSE(fz.slave.armed()); // not while NSS is low
    setNss(true);
    fz.nss(); // the rise arms it
    CHECK(fz.slave.armed());
    CHECK(fz.slave.counter(Counter::NotArmed) == 1U);
}

TEST_CASE("spi slave: same-level NSS glitches mid-frame and while idle are ignored")
{
    Fixture fx;
    fx.reply(0x11, 16);
    // Idle glitch while NSS is high and 0 bytes clocked: ignored completely.
    now = 900;
    setNss(true);
    fx.nss();
    CHECK(fx.slave.counter(Counter::NssFalls) == 0U);
    CHECK(fx.slave.counter(Counter::Transfers) == 0U);
    CHECK(fx.slave.counter(Counter::NotArmed) == 0U);

    // Real fall, then a mid-frame EXTI glitch while NSS stays low: must not
    // reset SPI2 or truncate the transfer.
    now = 1000;
    setNss(false);
    fx.nss();
    rxStream().NDTR.value -= 4U;
    now = 1004;
    fx.nss(); // spurious edge while NSS is still low
    CHECK(fx.slave.counter(Counter::Transfers) == 0U);
    CHECK(fx.slave.counter(Counter::NssFalls) == 1U);
    CHECK(fx.slave.counter(Counter::NotArmed) == 0U);
    CHECK(fx.slave.armed());

    // Remaining bytes clock in and the real rise finishes the whole frame.
    rxStream().NDTR.value -= 12U;
    now = 1020;
    setNss(true);
    fx.nss();
    CHECK(fx.slave.counter(Counter::Transfers) == 1U);
    CHECK(fx.slave.counter(Counter::NssFalls) == 1U);
    CHECK(fx.slave.counter(Counter::NotArmed) == 0U);
    Frame frame;
    REQUIRE(fx.slave.takeFrame(frame));
    CHECK(frame.data.size() == 16U);
    fx.slave.releaseFrame();
}

TEST_CASE("spi slave: a short frame whose both edges came before the interrupt")
{
    Fixture fx;
    fx.reply(0x11, 16);
    now = 500;
    rxStream().NDTR.value -= 4U;
    fx.nss(); // NSS already back high
    CHECK(fx.slave.counter(Counter::NssFalls) == 1U);
    CHECK(fx.slave.counter(Counter::Transfers) == 1U);
}

TEST_CASE("spi slave: DMA and SPI errors are counted, the frame dropped, the next exchange recovers")
{
    Fixture fx;
    fx.reply(0x11, 16);
    now = 100;
    setNss(false);
    fx.nss();
    // A transfer error on the RX stream (stream 3: LISR bits 22..27).
    dma.regs.LISR = DMA_LISR_TEIF3;
    fx.slave.onDmaInterrupt();
    CHECK(fx.slave.counter(Counter::DmaErr) == 1U);
    CHECK(dma.regs.LIFCR.value == (DMA_LIFCR_CTEIF3 >> 0)); // cleared (write-1 to clear)
    // And a direct-mode error on the TX stream (stream 4: HISR bits 0..5).
    dma.regs.LISR = 0;
    dma.regs.HISR = DMA_HISR_DMEIF4;
    fx.slave.onDmaInterrupt();
    CHECK(fx.slave.counter(Counter::DmaErr) == 2U);
    CHECK(dma.regs.HIFCR.value == DMA_HIFCR_CDMEIF4);
    dma.regs.HISR = 0;
    // An SPI overrun.
    spi.SR = SPI_SR_OVR;
    fx.slave.onSpiInterrupt();
    CHECK(fx.slave.counter(Counter::SpiErr) == 1U);
    CHECK((spi.CR2.value & SPI_CR2_ERRIE) == 0U); // one count per exchange
    rxStream().NDTR.value -= 16U;
    now = 120;
    setNss(true);
    fx.nss();
    Frame frame;
    CHECK_FALSE(fx.slave.takeFrame(frame)); // the broken frame isn't handed
    CHECK(fx.slave.counter(Counter::Transfers) == 0U);
    // Re-armed from reset: errors on again, and the next exchange is good.
    CHECK((spi.CR2.value & SPI_CR2_ERRIE) != 0U);
    spi.SR = 0;
    fx.exchange(16, 200, 220);
    CHECK(fx.slave.counter(Counter::Transfers) == 1U);
    CHECK(fx.slave.takeFrame(frame));
}

TEST_CASE("spi slave: the rise clears SPE before the streams are off, against RM0383's order (simulation/D-73)")
{
    Fixture fx;
    fx.reply(0x11, 16);
    CHECK_FALSE(hw_rules::take(f4_model::rules::kSpiDmaClose));
    fx.exchange(10, 100, 110);
    // A change that fixes the order makes this fail: turn the rule on in rules.hpp and drop the case.
    CHECK(hw_rules::take(f4_model::rules::kSpiDmaClose));
}

TEST_CASE("spi slave: a frame the task hasn't taken is replaced and counted")
{
    Fixture fx;
    fx.reply(0x11, 16);
    fx.exchange(10, 100, 110);
    fx.exchange(12, 200, 212);
    CHECK(fx.slave.counter(Counter::RxOverrun) == 1U);
    CHECK(fx.slave.counter(Counter::Transfers) == 2U);
    Frame frame;
    REQUIRE(fx.slave.takeFrame(frame));
    CHECK(frame.data.size() == 12U);
    CHECK(frame.end_us == 212);
    // While the task holds a frame, the newest one is dropped instead.
    fx.exchange(14, 300, 314);
    CHECK(fx.slave.counter(Counter::RxOverrun) == 2U);
    fx.slave.releaseFrame();
    CHECK_FALSE(fx.slave.takeFrame(frame));
}
