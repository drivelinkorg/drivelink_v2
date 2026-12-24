// The STM32 SPI (H7 IP) DMA master and the GPIO helper on a register model
// (tests/stm32_spi_shim). The test plays the SPI and DMA hardware: it
// "completes" a transfer by moving the TX buffer into the RX buffer,
// zeroing the stream counts, raising EOT and calling the interrupt entry.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "stm32_gpio/gpio.hpp"
#include "stm32_spi/master.hpp"
#include "stm32_spi/spi_math.hpp"
#include "stm32_spi/spi_regs.hpp"
#include "stm32h7xx.h"

namespace spi_shim {
GPIO_TypeDef gpio[kPorts];
RCC_TypeDef rcc;
uint32_t primask = 0;
uint32_t nvic_priority[kIrqs];
bool nvic_enabled[kIrqs];
} // namespace spi_shim

namespace {

using namespace stm32_spi;
using namespace stm32_spi::regs;

// SPI1 and SPI2 on DMA1 streams 0-3, SPI4 on DMA1 streams 6-7 (the HISR
// half), SPI5 on DMA2 streams 0-1, with the H723's numbers.
std::array<SPI_TypeDef, 4> spis;
std::array<DMA_TypeDef, 2> dmas;
std::array<DMA_Stream_TypeDef, 16> streams;
std::array<DMAMUX_Channel_TypeDef, 16> muxes;

DmaLink link(uint8_t dma, uint8_t stream, uint8_t request, int16_t irq)
{
    const size_t i = (dma - 1U) * 8U + stream;
    return {reinterpret_cast<uintptr_t>(&streams[i]), reinterpret_cast<uintptr_t>(&muxes[i]), stream, request, irq};
}

const std::array<UnitInfo, 4> &testUnits()
{
    static const std::array<UnitInfo, 4> table{{
        {1, reinterpret_cast<uintptr_t>(&spis[0]), Bus::Apb2, 12, KernelClock::Spi123, 35,
         reinterpret_cast<uintptr_t>(&dmas[0]), 1, link(1, 0, 37, 11), link(1, 1, 38, 12)},
        {2, reinterpret_cast<uintptr_t>(&spis[1]), Bus::Apb1, 14, KernelClock::Spi123, 36,
         reinterpret_cast<uintptr_t>(&dmas[0]), 1, link(1, 2, 39, 13), link(1, 3, 40, 14)},
        {4, reinterpret_cast<uintptr_t>(&spis[2]), Bus::Apb2, 13, KernelClock::Spi45, 84,
         reinterpret_cast<uintptr_t>(&dmas[0]), 1, link(1, 6, 83, 17), link(1, 7, 84, 47)},
        {5, reinterpret_cast<uintptr_t>(&spis[3]), Bus::Apb2, 20, KernelClock::Spi45, 85,
         reinterpret_cast<uintptr_t>(&dmas[1]), 2, link(2, 0, 85, 56), link(2, 1, 86, 57)},
    }};
    return table;
}

enum class Ev : uint8_t { CsLow, CsHigh, Now, Sck, Spe1, Cstart, Spe0, IerOff, IerEot };
struct Event {
    Ev kind;
    uint32_t value = 0;
};

std::vector<Event> events;
int64_t now_us = 0;
unsigned sleeps = 0;
int complete_on_sleep = -1; ///< complete the active SPI2 transfer at this sleep

alignas(32) std::array<uint8_t, 4096> dma_region;
std::array<uint8_t, 64> outside; ///< not in the DMA region

uint8_t *buf(size_t offset) { return dma_region.data() + offset; }

constexpr uint8_t code(char port, uint8_t pin) { return static_cast<uint8_t>(((port - 'A') << 4) | pin); }
constexpr uint8_t kCs0 = code('B', 12);
constexpr uint8_t kCs1 = code('B', 11);

size_t indexOf(const std::vector<Event> &log, Ev kind, uint32_t value = UINT32_MAX, size_t from = 0)
{
    for (size_t i = from; i < log.size(); ++i) {
        if (log[i].kind == kind && (value == UINT32_MAX || log[i].value == value)) { return i; }
    }
    return SIZE_MAX;
}

uint8_t *bufferAt(uint32_t low32)
{
    for (size_t offset = 0; offset < dma_region.size(); ++offset) {
        if (static_cast<uint32_t>(reinterpret_cast<uintptr_t>(buf(offset))) == low32) { return buf(offset); }
    }
    return nullptr;
}

/// The hardware finishes SPIn's transfer: TX looped back into RX (each byte
/// + `add`), the stream counts at 0, EOT raised, then the interrupt.
void complete(size_t spi_index, size_t rx_stream, size_t tx_stream, uint8_t add = 0, bool drained = true)
{
    auto &rx = streams[rx_stream];
    auto &tx = streams[tx_stream];
    REQUIRE((rx.CR & kDmaEn) != 0U);
    REQUIRE((tx.CR & kDmaEn) != 0U);
    uint8_t *in = bufferAt(rx.M0AR);
    const uint8_t *out = bufferAt(tx.M0AR);
    REQUIRE(in != nullptr);
    REQUIRE(out != nullptr);
    for (uint32_t i = 0; i < tx.NDTR; ++i) { in[i] = static_cast<uint8_t>(out[i] + add); }
    tx.NDTR = 0;
    tx.CR &= ~kDmaEn;
    if (drained) {
        rx.NDTR = 0;
        rx.CR &= ~kDmaEn;
    }
    spis[spi_index].SR |= kSrEot | kSrTxtf;
    stm32_spi::spiIrq(testUnits()[spi_index].unit);
}

void completeSpi2(uint8_t add = 0) { complete(1, 2, 3, add); }

struct Fresh {
    Fresh()
    {
        spis = {};
        dmas = {};
        streams = {};
        muxes = {};
        for (auto &port : spi_shim::gpio) { port = GPIO_TypeDef{}; }
        spi_shim::rcc = RCC_TypeDef{};
        spi_shim::primask = 0;
        for (int i = 0; i < spi_shim::kIrqs; ++i) {
            spi_shim::nvic_priority[i] = 0;
            spi_shim::nvic_enabled[i] = false;
        }
        events.clear();
        now_us = 1000;
        sleeps = 0;
        complete_on_sleep = -1;
        dma_region.fill(0);
        setClocks(80'000'000, 80'000'000);
    }
};

} // namespace

// -- the register and platform model ----------------------------------------

void spi_shim::write(void *reg, Reg which, uint32_t value)
{
    switch (which) {
    case Reg::SpiCr1: {
        auto &r = *static_cast<HookedReg<Reg::SpiCr1> *>(reg);
        const bool was_on = (r.value & kCr1Spe) != 0U;
        r.value = value & ~kCr1Cstart;
        if (!was_on && (value & kCr1Spe) != 0U) { events.push_back({Ev::Spe1}); }
        if (was_on && (value & kCr1Spe) == 0U) { events.push_back({Ev::Spe0}); }
        if ((value & kCr1Cstart) != 0U) { events.push_back({Ev::Cstart}); }
        return;
    }
    case Reg::SpiIer: {
        auto &r = *static_cast<HookedReg<Reg::SpiIer> *>(reg);
        r.value = value;
        events.push_back({value == 0U ? Ev::IerOff : Ev::IerEot});
        return;
    }
    case Reg::SpiIfcr: {
        auto *spi = reinterpret_cast<SPI_TypeDef *>(static_cast<char *>(reg) - offsetof(SPI_TypeDef, IFCR));
        spi->SR &= ~(value & kIfcrAll);
        return;
    }
    case Reg::GpioBsrr: {
        auto *port = reinterpret_cast<GPIO_TypeDef *>(static_cast<char *>(reg) - offsetof(GPIO_TypeDef, BSRR));
        const auto port_index = static_cast<uint32_t>(port - &spi_shim::gpio[0]);
        for (uint32_t pin = 0; pin < 16U; ++pin) {
            const uint32_t pin_code = (port_index << 4U) | pin;
            if ((value & (1U << pin)) != 0U) {
                port->ODR |= 1U << pin;
                events.push_back({Ev::CsHigh, pin_code});
            }
            if ((value & (1U << (pin + 16U))) != 0U) {
                port->ODR &= ~(1U << pin);
                events.push_back({Ev::CsLow, pin_code});
            }
        }
        return;
    }
    case Reg::DmaLifcr: {
        auto *dma = reinterpret_cast<DMA_TypeDef *>(static_cast<char *>(reg) - offsetof(DMA_TypeDef, LIFCR));
        dma->LISR &= ~value;
        return;
    }
    case Reg::DmaHifcr: {
        auto *dma = reinterpret_cast<DMA_TypeDef *>(static_cast<char *>(reg) - offsetof(DMA_TypeDef, HIFCR));
        dma->HISR &= ~value;
        return;
    }
    }
}

std::span<const UnitInfo> stm32_spi::units() noexcept { return testUnits(); }

int64_t stm32_spi::os::nowUs() noexcept
{
    events.push_back({Ev::Now, static_cast<uint32_t>(now_us)});
    return now_us;
}

void stm32_spi::os::waitSckPeriod(uint32_t sck_hz) noexcept { events.push_back({Ev::Sck, sck_hz}); }

bool stm32_spi::os::inDmaRegion(const void *p, size_t len) noexcept
{
    const auto *begin = static_cast<const uint8_t *>(p);
    return begin >= dma_region.data() && begin + len <= dma_region.data() + dma_region.size();
}

void stm32_spi::os::sleepTick() noexcept
{
    now_us += 10'000; // H723 FreeRTOS tick
    if (static_cast<int>(sleeps++) == complete_on_sleep) { completeSpi2(); }
}

// -- open and close ------------------------------------------------------------

TEST_CASE("stm32 spi: open sets the clocks, DMAMUX, the divider and priority 6")
{
    Fresh fresh;
    Master spi;
    REQUIRE(spi.open(2, 10'000'000) == kOk);
    CHECK(spi.actualHz() == 10'000'000U);
    CHECK((spi_shim::rcc.APB1LENR & (1U << 14)) != 0U);
    CHECK((spi_shim::rcc.APB1LRSTR & (1U << 14)) == 0U);
    CHECK((spi_shim::rcc.AHB1ENR & 1U) != 0U); // DMA1
    CHECK(muxes[2].CCR == 39U);                 // SPI2 RX
    CHECK(muxes[3].CCR == 40U);                 // SPI2 TX
    CHECK(((spis[1].CFG1 >> kCfg1MbrPos) & 7U) == 2U);
    CHECK(((spis[1].CFG1 >> kCfg1CrcsizePos) & 0x1FU) == 7U); // CRCSIZE at its reset value
    CHECK((spis[1].CFG2 & (kCfg2Master | kCfg2Ssm | kCfg2Afcntr)) == (kCfg2Master | kCfg2Ssm | kCfg2Afcntr));
    CHECK(spis[1].CR1.value == kCr1Ssi); // SPE off until a transfer
    for (const int irq : {36, 13, 14}) {
        CHECK(spi_shim::nvic_enabled[irq]);
        CHECK(spi_shim::nvic_priority[irq] == 6U);
    }

    Master other;
    CHECK(other.open(2, 10'000'000) == kErrBusy);
    CHECK(spi.open(1, 10'000'000) == kErrBusy);
    CHECK(other.open(5, 10'000'000) == kOk);
    CHECK((spi_shim::rcc.AHB1ENR & 2U) != 0U); // DMA2 for SPI5
    CHECK(muxes[8].CCR == 85U);

    CHECK(spi.close() == kOk);
    CHECK((spi_shim::rcc.APB1LENR & (1U << 14)) == 0U);
    CHECK(muxes[2].CCR == 0U);
    CHECK(spis[1].CFG2 == 0U);
    CHECK_FALSE(spi_shim::nvic_enabled[36]);
    CHECK(spi.close() == kOk); // idempotent
    Master third;
    CHECK(third.open(2, 20'000'000) == kOk);
    CHECK(third.actualHz() == 20'000'000U);
}

TEST_CASE("stm32 spi: SPI6, unknown units, no clock and unreachable rates are refused")
{
    Fresh fresh;
    Master spi;
    CHECK(spi.open(6, 10'000'000) == kErrInvalidArg); // BDMA unit: not supported (multi_controller/D-164)
    CHECK(spi.open(3, 10'000'000) == kErrInvalidArg); // not in this table
    CHECK(spi.open(2, 100'000) == kErrInvalidArg);    // below /256
    setClocks(0, 80'000'000);
    CHECK(spi.open(2, 10'000'000) == kErrInvalidArg);
    CHECK(spi.open(4, 10'000'000) == kOk); // SPI4/5 have their own kernel clock
    CHECK_FALSE(spi_shim::nvic_enabled[36]);
}

TEST_CASE("stm32 spi: slots need a valid pin, mode and DMA-region buffers")
{
    Fresh fresh;
    Master spi;
    CHECK(spi.addSlot(0, kCs0, 0, buf(0), buf(64), 64) == kErrInvalidArg); // not open
    REQUIRE(spi.open(2, 10'000'000) == kOk);
    CHECK(spi.addSlot(4, kCs0, 0, buf(0), buf(64), 64) == kErrInvalidArg);
    CHECK(spi.addSlot(0, kCs0, 4, buf(0), buf(64), 64) == kErrInvalidArg);
    CHECK(spi.addSlot(0, kCs0, 0, outside.data(), buf(64), 64) == kErrInvalidArg); // multi_controller/D-46
    CHECK(spi.addSlot(0, kCs0, 0, buf(0), outside.data(), 64) == kErrInvalidArg);
    CHECK(spi.addSlot(0, kCs0, 0, buf(4090), buf(64), 64) == kErrInvalidArg); // runs past the region
    CHECK(spi.addSlot(0, kCs0, 0, buf(0), buf(64), 0) == kErrInvalidArg);
    CHECK(spi.addSlot(0, 0xB0, 0, buf(0), buf(64), 64) == kErrInvalidArg);
    REQUIRE(spi.addSlot(0, kCs0, 0, buf(0), buf(64), 64) == kOk);
    CHECK(spi.addSlot(0, kCs1, 0, buf(128), buf(192), 64) == kErrBusy); // slot taken
    CHECK(spi.addSlot(1, kCs0, 0, buf(128), buf(192), 64) == kErrBusy); // pin taken
    // The chip select idles high as an output.
    CHECK((spi_shim::gpio[1].ODR & (1U << 12)) != 0U);
    CHECK(((spi_shim::gpio[1].MODER >> 24U) & 3U) == 1U);
    CHECK(spi.txBuffer(0) == buf(0));
    CHECK(spi.txBuffer(1) == nullptr);
}

// -- transfers -------------------------------------------------------------------

TEST_CASE("stm32 spi: one transfer: the DMA setup, the chip-select order and the timestamp")
{
    Fresh fresh;
    Master spi;
    REQUIRE(spi.open(2, 10'000'000) == kOk);
    REQUIRE(spi.addSlot(0, kCs0, 1, buf(0), buf(64), 64) == kOk);
    for (uint8_t i = 0; i < 12; ++i) { spi.txBuffer(0)[i] = static_cast<uint8_t>(0x10 + i); }
    events.clear();
    now_us = 5000;
    int32_t error = -1;
    REQUIRE(spi.queue(0, 12, error));
    CHECK(error == kOk);
    CHECK(spi.busy());
    CHECK(spi.poll(0).pending);

    // The DMA streams and the SPI configuration.
    auto &spi2 = spis[1];
    auto &rx = streams[2];
    auto &tx = streams[3];
    CHECK(rx.PAR == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&spi2.RXDR)));
    CHECK(rx.M0AR == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(buf(64))));
    CHECK(rx.NDTR == 12U);
    CHECK((rx.CR & (3U << 6)) == 0U); // peripheral to memory
    CHECK((rx.CR & (kDmaEn | kDmaMinc | kDmaTeie)) == (kDmaEn | kDmaMinc | kDmaTeie));
    CHECK(tx.PAR == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&spi2.TXDR)));
    CHECK(tx.M0AR == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(buf(0))));
    CHECK(tx.NDTR == 12U);
    CHECK((tx.CR & (3U << 6)) == kDmaDirMemToPeriph);
    CHECK(rx.FCR == 0U); // direct mode
    CHECK(spi2.CR2 == 12U);
    CHECK((spi2.CFG1 & (kCfg1Rxdmaen | kCfg1Txdmaen)) == (kCfg1Rxdmaen | kCfg1Txdmaen));
    CHECK((spi2.CFG2 & (kCfg2Cpol | kCfg2Cpha)) == kCfg2Cpha); // mode 1
    CHECK(spi2.IER.value == kIerEotie);

    // CS low, then the timestamp, one SCK period, SPE and CSTART.
    const size_t cs_low = indexOf(events, Ev::CsLow, kCs0);
    const size_t stamp = indexOf(events, Ev::Now, UINT32_MAX, cs_low);
    const size_t setup = indexOf(events, Ev::Sck, 10'000'000, stamp);
    const size_t spe = indexOf(events, Ev::Spe1, UINT32_MAX, setup);
    const size_t start = indexOf(events, Ev::Cstart, UINT32_MAX, spe);
    CHECK(cs_low < stamp);
    CHECK(stamp < setup);
    CHECK(setup < spe);
    CHECK(start != SIZE_MAX);
    CHECK(indexOf(events, Ev::IerEot) < cs_low);

    events.clear();
    now_us = 9000;
    completeSpi2(1);
    // EOT: interrupts off, one SCK period, SPE off, then CS high.
    const size_t ier_off = indexOf(events, Ev::IerOff);
    const size_t hold = indexOf(events, Ev::Sck, 10'000'000, ier_off);
    const size_t spe_off = indexOf(events, Ev::Spe0, UINT32_MAX, hold);
    const size_t cs_high = indexOf(events, Ev::CsHigh, kCs0, spe_off);
    CHECK(ier_off < hold);
    CHECK(hold < spe_off);
    CHECK(cs_high != SIZE_MAX);
    CHECK((spi2.CFG1 & (kCfg1Rxdmaen | kCfg1Txdmaen)) == 0U);
    CHECK((spi2.SR & kSrEot) == 0U);
    CHECK_FALSE(spi.busy());

    const Completion done = spi.poll(0);
    CHECK_FALSE(done.pending);
    CHECK(done.error == kOk);
    REQUIRE(done.len == 12U);
    CHECK(done.rx == buf(64));
    CHECK(done.rx[0] == 0x11);
    CHECK(done.rx[11] == 0x1C);
    CHECK(done.has_start);
    CHECK(done.start_us == 5000); // read when CS went low, not at EOT
    CHECK(spi.poll(0).pending);   // reported once
}

TEST_CASE("stm32 spi: two slots queued back to back run in order from the EOT interrupt")
{
    Fresh fresh;
    Master spi;
    REQUIRE(spi.open(2, 10'000'000) == kOk);
    REQUIRE(spi.addSlot(0, kCs0, 0, buf(0), buf(64), 64) == kOk);
    REQUIRE(spi.addSlot(1, kCs1, 3, buf(128), buf(192), 64) == kOk);
    std::memset(spi.txBuffer(0), 0xA0, 8);
    std::memset(spi.txBuffer(1), 0xB0, 16);
    events.clear();
    now_us = 100;
    int32_t error = -1;
    REQUIRE(spi.queue(0, 8, error));
    now_us = 150;
    REQUIRE(spi.queue(1, 16, error));
    CHECK(indexOf(events, Ev::CsLow, kCs1) == SIZE_MAX); // waits for slot 0
    CHECK(streams[2].NDTR == 8U);

    now_us = 400;
    completeSpi2();
    // Slot 0's CS goes high before slot 1's goes low, all inside the interrupt.
    const size_t cs0_high = indexOf(events, Ev::CsHigh, kCs0);
    const size_t cs1_low = indexOf(events, Ev::CsLow, kCs1);
    REQUIRE(cs0_high != SIZE_MAX);
    REQUIRE(cs1_low != SIZE_MAX);
    CHECK(cs0_high < cs1_low);
    CHECK(indexOf(events, Ev::Cstart, UINT32_MAX, cs1_low) != SIZE_MAX);
    CHECK(streams[2].NDTR == 16U);
    CHECK(streams[3].M0AR == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(buf(128))));
    CHECK((spis[1].CFG2 & (kCfg2Cpol | kCfg2Cpha)) == (kCfg2Cpol | kCfg2Cpha)); // mode 3
    CHECK(spis[1].CR2 == 16U);

    now_us = 700;
    completeSpi2();
    const Completion first = spi.poll(0);
    const Completion second = spi.poll(1);
    CHECK_FALSE(first.pending);
    CHECK_FALSE(second.pending);
    CHECK(first.start_us == 100);
    CHECK(second.start_us == 400); // started from the EOT interrupt
    CHECK(first.len == 8U);
    CHECK(second.len == 16U);
    CHECK(second.rx[15] == 0xB0);
}

TEST_CASE("stm32 spi: one transfer runs at its own slower clock, the next at the unit's")
{
    Fresh fresh;
    Master spi;
    REQUIRE(spi.open(2, 10'000'000) == kOk);
    REQUIRE(spi.addSlot(0, kCs0, 0, buf(0), buf(64), 64) == kOk);
    REQUIRE(spi.addSlot(1, kCs1, 0, buf(128), buf(192), 64) == kOk);
    const auto mbr = [] { return (spis[1].CFG1 >> kCfg1MbrPos) & 7U; };
    int32_t error = -1;
    CHECK_FALSE(spi.queue(0, 4, error, 200'000)); // below /256
    CHECK(error == kErrInvalidArg);
    CHECK_FALSE(spi.slotBusy(0));

    events.clear();
    REQUIRE(spi.queue(0, 5, error, 400'000));
    REQUIRE(spi.queue(1, 4, error));
    CHECK(mbr() == 7U); // 80 MHz / 256 = 312.5 kHz
    CHECK(indexOf(events, Ev::Sck, 312'500) != SIZE_MAX);
    completeSpi2();
    CHECK(mbr() == 2U); // the queued slot runs at 10 MHz
    completeSpi2();
    CHECK(spi.poll(0).len == 5U);
    CHECK(spi.actualHz() == 10'000'000U);

    // A limit above the unit's clock changes nothing.
    REQUIRE(spi.queue(0, 4, error, 40'000'000));
    CHECK(mbr() == 2U);
    completeSpi2();
}

TEST_CASE("stm32 spi: a busy slot is refused without an error, a bad length with one")
{
    Fresh fresh;
    Master spi;
    REQUIRE(spi.open(2, 10'000'000) == kOk);
    REQUIRE(spi.addSlot(0, kCs0, 0, buf(0), buf(64), 64) == kOk);
    int32_t error = -1;
    CHECK_FALSE(spi.slotBusy(0));
    REQUIRE(spi.queue(0, 4, error));
    CHECK(spi.slotBusy(0));
    CHECK_FALSE(spi.slotBusy(4));
    CHECK_FALSE(spi.queue(0, 4, error)); // in the hardware
    CHECK(error == kOk);
    CHECK_FALSE(spi.queue(1, 4, error)); // no such slot
    CHECK(error == kErrInvalidArg);
    completeSpi2();
    CHECK_FALSE(spi.slotBusy(0)); // done, not yet polled
    CHECK_FALSE(spi.queue(0, 0, error));
    CHECK(error == kErrInvalidArg);
    CHECK_FALSE(spi.queue(0, 65, error));
    CHECK(error == kErrInvalidArg);
    // A finished slot that hasn't been polled can be queued again.
    CHECK(spi.queue(0, 64, error));
    CHECK(error == kOk);
    completeSpi2(); // the destructor's close refuses while a transfer runs
}

TEST_CASE("stm32 spi: close while a transfer is pending")
{
    Fresh fresh;
    Master spi;
    REQUIRE(spi.open(2, 10'000'000) == kOk);
    REQUIRE(spi.addSlot(0, kCs0, 0, buf(0), buf(64), 64) == kOk);
    REQUIRE(spi.addSlot(1, kCs1, 0, buf(128), buf(192), 64) == kOk);
    const auto cs_mode = [](uint8_t pin) {
        return (spi_shim::gpio[pin >> 4U].MODER >> (2U * (pin & 15U))) & 3U;
    };
    CHECK(cs_mode(kCs0) == 1U); // output
    CHECK(cs_mode(kCs1) == 1U);
    int32_t error = -1;
    REQUIRE(spi.queue(0, 8, error));
    REQUIRE(spi.queue(1, 8, error));
    CHECK(spi.close() == kErrBusy); // nothing changes
    CHECK((spi_shim::rcc.APB1LENR & (1U << 14)) != 0U);
    CHECK_FALSE(spi.removeSlot(0)); // in the hardware
    CHECK(spi.removeSlot(1));       // only queued: dequeued
    CHECK(cs_mode(kCs0) == 1U);
    CHECK(cs_mode(kCs1) == 3U);    // analog

    // A drain that runs out leaves it pending; one that sees EOT succeeds.
    CHECK_FALSE(spi.drain(0));
    CHECK(sleeps == 0U);
    CHECK_FALSE(spi.drain(20));
    CHECK(sleeps == 2U);
    complete_on_sleep = 2;
    CHECK(spi.drain(20));
    CHECK(indexOf(events, Ev::CsLow, kCs1) == SIZE_MAX); // the removed slot never ran
    CHECK(spi.removeSlot(0));
    CHECK(cs_mode(kCs0) == 3U);
    REQUIRE(spi.addSlot(1, kCs1, 0, buf(128), buf(192), 64) == kOk);
    CHECK(spi.close() == kOk);
    CHECK(cs_mode(kCs1) == 3U);    // close releases remaining slots too
    CHECK((spi_shim::rcc.APB1LENR & (1U << 14)) == 0U);
}

TEST_CASE("stm32 spi: a DMA transfer error fails the slot and the queue goes on")
{
    Fresh fresh;
    Master spi;
    REQUIRE(spi.open(2, 10'000'000) == kOk);
    REQUIRE(spi.addSlot(0, kCs0, 0, buf(0), buf(64), 64) == kOk);
    REQUIRE(spi.addSlot(1, kCs1, 0, buf(128), buf(192), 64) == kOk);
    int32_t error = -1;
    REQUIRE(spi.queue(0, 8, error));
    REQUIRE(spi.queue(1, 8, error));
    events.clear();
    dmas[0].LISR |= kDmaFlagTe << kDmaFlagShift[3]; // TX stream 3
    stm32_spi::dmaIrq(1, 3);
    CHECK(dmas[0].LISR == 0U);
    CHECK(spi.dmaErrors() == 1U);
    CHECK(indexOf(events, Ev::CsHigh, kCs0) < indexOf(events, Ev::CsLow, kCs1));
    const Completion failed = spi.poll(0);
    CHECK_FALSE(failed.pending);
    CHECK(failed.error == kErrIo);
    CHECK(failed.len == 0U);
    completeSpi2();
    CHECK(spi.poll(1).error == kOk);
}

TEST_CASE("stm32 spi: streams 4-7 use HISR, and EOT before the RX stream drains is an error")
{
    Fresh fresh;
    Master spi;
    REQUIRE(spi.open(4, 10'000'000) == kOk); // DMA1 streams 6 and 7
    REQUIRE(spi.addSlot(0, kCs0, 0, buf(0), buf(64), 64) == kOk);
    int32_t error = -1;
    REQUIRE(spi.queue(0, 8, error));
    CHECK(muxes[6].CCR == 83U);
    dmas[0].HISR |= kDmaFlagTe << kDmaFlagShift[2]; // stream 6
    stm32_spi::dmaIrq(1, 6);
    CHECK(dmas[0].HISR == 0U);
    CHECK(spi.poll(0).error == kErrIo);

    REQUIRE(spi.queue(0, 8, error));
    complete(2, 6, 7, 0, false); // RX count still 8
    const Completion done = spi.poll(0);
    CHECK_FALSE(done.pending);
    CHECK(done.error == kErrIo);
    CHECK(spi.dmaErrors() == 2U);
}

TEST_CASE("stm32 spi: interrupts with nothing in the hardware only clear")
{
    Fresh fresh;
    Master spi;
    REQUIRE(spi.open(2, 10'000'000) == kOk);
    spis[1].SR |= kSrEot;
    stm32_spi::spiIrq(2);
    CHECK((spis[1].SR & kSrEot) == 0U);
    CHECK(spis[1].IER.value == 0U);
    stm32_spi::spiIrq(3); // no master
    stm32_spi::dmaIrq(2, 5);
}
