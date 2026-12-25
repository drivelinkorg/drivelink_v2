// STM32 SPI (H7 IP) DMA master (see stm32_spi/master.hpp). Register bits
// are from RM0468; spi_units_h72x.cpp checks them against the CMSIS names.
#include "stm32_spi/master.hpp"

#include <initializer_list>

#include "stm32_gpio/gpio.hpp"
#include "stm32_spi/spi_math.hpp"
#include "stm32_spi/spi_regs.hpp"
#include "stm32h7xx.h"

namespace stm32_spi {
namespace {

using namespace regs;

constexpr uint8_t kMaxUnitNumber = 7;
Master *g_masters[kMaxUnitNumber + 1]{};
uint32_t g_spi123_hz = 0;
uint32_t g_spi45_hz = 0;

/// The RX stream's count must reach 0 at EOT; the DMA moves the last byte
/// from the RX FIFO within a few bus cycles. Reads, not time.
constexpr int kRxDrainReads = 256;

class IrqMask {
public:
    IrqMask() noexcept : m_primask(__get_PRIMASK()) { __disable_irq(); }
    ~IrqMask() { __set_PRIMASK(m_primask); }
    IrqMask(const IrqMask &) = delete;
    IrqMask &operator=(const IrqMask &) = delete;

private:
    uint32_t m_primask;
};

void readBack(const volatile uint32_t &reg) noexcept
{
    const uint32_t value = reg;
    (void)value;
}

SPI_TypeDef &spiOf(const UnitInfo &info) noexcept { return *reinterpret_cast<SPI_TypeDef *>(info.base); }
DMA_TypeDef &dmaOf(const UnitInfo &info) noexcept { return *reinterpret_cast<DMA_TypeDef *>(info.dma); }
DMA_Stream_TypeDef &streamOf(const DmaLink &link) noexcept
{
    return *reinterpret_cast<DMA_Stream_TypeDef *>(link.stream);
}
DMAMUX_Channel_TypeDef &muxOf(const DmaLink &link) noexcept
{
    return *reinterpret_cast<DMAMUX_Channel_TypeDef *>(link.mux_channel);
}

volatile uint32_t &enableReg(const UnitInfo &info) noexcept
{
    return info.bus == Bus::Apb1 ? RCC->APB1LENR : RCC->APB2ENR;
}

volatile uint32_t &resetReg(const UnitInfo &info) noexcept
{
    return info.bus == Bus::Apb1 ? RCC->APB1LRSTR : RCC->APB2RSTR;
}

/// A register's or buffer's address as the DMA takes it (32 bits on the target).
uint32_t dmaAddress(const volatile void *data) noexcept
{
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(data));
}

/// Clear every flag of one stream (LIFCR for streams 0-3, HIFCR for 4-7).
void clearStreamFlags(DMA_TypeDef &dma, uint8_t index) noexcept
{
    const uint32_t bits = kDmaFlagsAll << kDmaFlagShift[index & 3U];
    if (index < 4U) {
        dma.LIFCR = bits;
    } else {
        dma.HIFCR = bits;
    }
}

uint32_t streamFlags(const DMA_TypeDef &dma, uint8_t index) noexcept
{
    const uint32_t reg = index < 4U ? dma.LISR : dma.HISR;
    return (reg >> kDmaFlagShift[index & 3U]) & kDmaFlagsAll;
}

/// Clear EN and wait for the stream to report it stopped (RM0468: EN reads
/// 0 once the current single transfer ends).
bool disableStream(DMA_Stream_TypeDef &stream) noexcept
{
    stream.CR = stream.CR & ~kDmaEn;
    for (int i = 0; i < kRxDrainReads; ++i) {
        if ((stream.CR & kDmaEn) == 0U) { return true; }
    }
    return (stream.CR & kDmaEn) == 0U;
}

void csWrite(uint8_t pin, bool level) noexcept { stm32_gpio::write(stm32_gpio::fromCode(pin), level); }

} // namespace

const UnitInfo *findUnit(uint8_t unit) noexcept
{
    for (const auto &info : units()) {
        if (info.unit == unit) { return &info; }
    }
    return nullptr;
}

void setClocks(uint32_t spi123_hz, uint32_t spi45_hz) noexcept
{
    g_spi123_hz = spi123_hz;
    g_spi45_hz = spi45_hz;
}

uint32_t clockHz(const UnitInfo &unit) noexcept
{
    return unit.clock == KernelClock::Spi45 ? g_spi45_hz : g_spi123_hz;
}

int32_t Master::open(uint8_t unit, uint32_t max_hz) noexcept
{
    if (isOpen()) { return kErrBusy; }
    const UnitInfo *info = findUnit(unit);
    if (info == nullptr || info->unit > kMaxUnitNumber) { return kErrInvalidArg; }
    const Divider divider = spiDivider(clockHz(*info), max_hz);
    if (!divider.valid) { return kErrInvalidArg; }
    {
        const IrqMask mask;
        if (g_masters[info->unit] != nullptr) { return kErrBusy; }
        g_masters[info->unit] = this;
    }
    m_info = info;
    m_hz = divider.hz;
    m_mbr = divider.mbr;
    m_fifo_head = 0;
    m_fifo_count = 0;
    m_active = -1;
    m_dma_errors = 0;
    for (auto &slot : m_slots) { slot = Slot{}; }

    const uint32_t bit = 1U << info->enable_bit;
    {
        const IrqMask mask;
        RCC->AHB1ENR = RCC->AHB1ENR | (1U << (info->dma_controller - 1U)); // DMA1EN bit 0, DMA2EN bit 1
        readBack(RCC->AHB1ENR);
        auto &enable = enableReg(*info);
        auto &reset = resetReg(*info);
        enable = enable | bit;
        readBack(enable);
        reset = reset | bit;
        readBack(reset);
        reset = reset & ~bit;
        readBack(reset);
    }
    for (const DmaLink *link : {&info->rx, &info->tx}) {
        (void)disableStream(streamOf(*link));
        clearStreamFlags(dmaOf(*info), link->index);
        muxOf(*link).CCR = link->request;
    }
    auto &spi = spiOf(*info);
    spi.CR1 = kCr1Ssi; // SPE stays 0
    spi.IER = 0;
    spi.CFG1 = kCfg1Base | (static_cast<uint32_t>(m_mbr) << kCfg1MbrPos);
    spi.CFG2 = kCfg2Base; // master; pins driven (AFCNTR) at mode 0 idle
    spi.IFCR = kIfcrAll;
    for (const int16_t irq : {info->irq, info->rx.irq, info->tx.irq}) {
        NVIC_SetPriority(static_cast<IRQn_Type>(irq), kIrqPriority);
        NVIC_ClearPendingIRQ(static_cast<IRQn_Type>(irq));
        NVIC_EnableIRQ(static_cast<IRQn_Type>(irq));
    }
    return kOk;
}

int32_t Master::close() noexcept
{
    if (!isOpen()) { return kOk; }
    const UnitInfo &info = *m_info;
    {
        const IrqMask mask;
        if (m_active >= 0) { return kErrBusy; }
        m_fifo_count = 0;
    }
    for (const int16_t irq : {info.irq, info.rx.irq, info.tx.irq}) {
        NVIC_DisableIRQ(static_cast<IRQn_Type>(irq));
    }
    auto &spi = spiOf(info);
    spi.IER = 0;
    spi.CR1 = 0;
    spi.CFG1 = kCfg1Base;
    spi.CFG2 = 0; // AFCNTR off: the pins float with the unit off
    readBack(spi.CFG2);
    for (const DmaLink *link : {&info.rx, &info.tx}) {
        (void)disableStream(streamOf(*link));
        clearStreamFlags(dmaOf(info), link->index);
        muxOf(*link).CCR = 0;
    }
    for (auto &slot : m_slots) {
        if (slot.state != State::Unused) {
            stm32_gpio::setAnalog(stm32_gpio::fromCode(slot.cs_pin));
            slot = Slot{};
        }
    }
    {
        const IrqMask mask;
        auto &enable = enableReg(info);
        enable = enable & ~(1U << info.enable_bit);
        readBack(enable);
        g_masters[info.unit] = nullptr;
    }
    m_info = nullptr;
    m_hz = 0;
    return kOk;
}

int32_t Master::addSlot(size_t index, uint8_t cs_pin, uint8_t mode, uint8_t *tx, uint8_t *rx,
                        size_t capacity) noexcept
{
    if (!isOpen() || index >= kMaxSlots || !validMode(mode) || tx == nullptr || rx == nullptr ||
        capacity == 0U || capacity > kTsizeMax || !stm32_gpio::isValid(stm32_gpio::fromCode(cs_pin)) ||
        !os::inDmaRegion(tx, capacity) || !os::inDmaRegion(rx, capacity)) {
        return kErrInvalidArg;
    }
    if (m_slots[index].state != State::Unused) { return kErrBusy; }
    for (const auto &slot : m_slots) {
        if (slot.state != State::Unused && slot.cs_pin == cs_pin) { return kErrBusy; }
    }
    const stm32_gpio::Pin pin = stm32_gpio::fromCode(cs_pin);
    stm32_gpio::enablePort(pin);
    stm32_gpio::setOutput(pin, true, stm32_gpio::Speed::Medium);
    Slot &slot = m_slots[index];
    slot.tx = tx;
    slot.rx = rx;
    slot.capacity = capacity;
    slot.cs_pin = cs_pin;
    slot.mode = mode;
    slot.len = 0;
    slot.state = State::Idle;
    return kOk;
}

bool Master::removeSlot(size_t index) noexcept
{
    if (!isOpen() || index >= kMaxSlots) { return false; }
    const IrqMask mask;
    Slot &slot = m_slots[index];
    if (slot.state == State::Active) { return false; }
    if (slot.state == State::Unused) { return true; }
    if (slot.state == State::Queued) {
        // Drop it from the FIFO, keeping the others' order.
        uint8_t kept[kMaxSlots]{};
        uint8_t count = 0;
        for (uint8_t i = 0; i < m_fifo_count; ++i) {
            const uint8_t queued = m_fifo[(m_fifo_head + i) % kMaxSlots];
            if (queued != index) { kept[count++] = queued; }
        }
        for (uint8_t i = 0; i < count; ++i) { m_fifo[i] = kept[i]; }
        m_fifo_head = 0;
        m_fifo_count = count;
    }
    stm32_gpio::setAnalog(stm32_gpio::fromCode(slot.cs_pin));
    slot = Slot{};
    return true;
}

uint8_t *Master::txBuffer(size_t index) noexcept
{
    if (!isOpen() || index >= kMaxSlots || m_slots[index].state == State::Unused) { return nullptr; }
    return m_slots[index].tx;
}

bool Master::queue(size_t index, size_t len, int32_t &error, uint32_t max_hz) noexcept
{
    error = kOk;
    if (!isOpen() || index >= kMaxSlots) {
        error = kErrInvalidArg;
        return false;
    }
    Slot &slot = m_slots[index];
    if (slot.state == State::Unused || len == 0U || len > slot.capacity) {
        error = kErrInvalidArg;
        return false;
    }
    Divider divider{true, m_mbr, m_hz};
    if (max_hz != 0U && max_hz < m_hz) {
        divider = spiDivider(clockHz(*m_info), max_hz);
        if (!divider.valid) {
            error = kErrInvalidArg;
            return false;
        }
    }
    const IrqMask mask;
    if (slot.state == State::Queued || slot.state == State::Active) { return false; }
    slot.mbr = divider.mbr;
    slot.hz = divider.hz;
    slot.len = len;
    slot.state = State::Queued;
    m_fifo[(m_fifo_head + m_fifo_count) % kMaxSlots] = static_cast<uint8_t>(index);
    m_fifo_count = static_cast<uint8_t>(m_fifo_count + 1U);
    if (m_active < 0) { startNext(); }
    return true;
}

Completion Master::poll(size_t index) noexcept
{
    Completion out{};
    if (!isOpen() || index >= kMaxSlots) {
        out.error = kErrInvalidArg;
        return out;
    }
    const IrqMask mask;
    Slot &slot = m_slots[index];
    if (slot.state == State::Done) {
        out.pending = false;
        out.rx = slot.rx;
        out.len = slot.len;
        out.has_start = true;
        out.start_us = slot.start_us;
        slot.state = State::Idle;
    } else if (slot.state == State::Failed) {
        out.pending = false;
        out.error = kErrIo;
        slot.state = State::Idle;
    }
    return out;
}

bool Master::busy() const noexcept { return m_active >= 0 || m_fifo_count != 0U; }

bool Master::slotBusy(size_t index) const noexcept
{
    if (index >= kMaxSlots) { return false; }
    const State state = m_slots[index].state;
    return state == State::Queued || state == State::Active;
}

bool Master::drain(uint32_t timeout_ms) noexcept
{
    if (!busy() || timeout_ms == 0U) { return !busy(); }
    const int64_t deadline = os::nowUs() + static_cast<int64_t>(timeout_ms) * 1000;
    while (busy() && os::nowUs() < deadline) { os::sleepTick(); }
    return !busy();
}

uint32_t Master::dmaErrors() const noexcept
{
    const IrqMask mask;
    return m_dma_errors;
}

void Master::startNext() noexcept
{
    // Interrupts are masked or this runs in the unit's own interrupt.
    if (m_active >= 0 || m_fifo_count == 0U) { return; }
    const uint8_t index = m_fifo[m_fifo_head];
    m_fifo_head = static_cast<uint8_t>((m_fifo_head + 1U) % kMaxSlots);
    m_fifo_count = static_cast<uint8_t>(m_fifo_count - 1U);
    startSlot(index);
}

void Master::startSlot(size_t index) noexcept
{
    const UnitInfo &info = *m_info;
    Slot &slot = m_slots[index];
    auto &spi = spiOf(info);
    auto &dma = dmaOf(info);
    auto &rx = streamOf(info.rx);
    auto &tx = streamOf(info.tx);
    m_active = static_cast<int8_t>(index);
    slot.state = State::Active;

    // SPE is 0 here (ES0491 §2.21.1: the unit is off between transfers).
    spi.IFCR = kIfcrAll;
    spi.CFG1 = kCfg1Base | (static_cast<uint32_t>(slot.mbr) << kCfg1MbrPos);
    uint32_t cfg2 = kCfg2Base;
    if ((slot.mode & 2U) != 0U) { cfg2 |= kCfg2Cpol; }
    if ((slot.mode & 1U) != 0U) { cfg2 |= kCfg2Cpha; }
    spi.CFG2 = cfg2;
    spi.CR2 = static_cast<uint32_t>(slot.len);

    clearStreamFlags(dma, info.rx.index);
    rx.PAR = dmaAddress(&spi.RXDR);
    rx.M0AR = dmaAddress(slot.rx);
    rx.NDTR = static_cast<uint32_t>(slot.len);
    rx.FCR = 0; // direct mode
    rx.CR = kDmaMinc | kDmaPlHigh | kDmaTeie;
    rx.CR = rx.CR | kDmaEn;
    spi.CFG1 = spi.CFG1 | kCfg1Rxdmaen;

    clearStreamFlags(dma, info.tx.index);
    tx.PAR = dmaAddress(&spi.TXDR);
    tx.M0AR = dmaAddress(slot.tx);
    tx.NDTR = static_cast<uint32_t>(slot.len);
    tx.FCR = 0;
    tx.CR = kDmaDirMemToPeriph | kDmaMinc | kDmaPlHigh | kDmaTeie;
    tx.CR = tx.CR | kDmaEn;
    spi.CFG1 = spi.CFG1 | kCfg1Txdmaen;

    spi.IER = kIerEotie; // EOT only (ES0491 §2.21.3)

    csWrite(slot.cs_pin, false);
    slot.start_us = os::nowUs();
    os::waitSckPeriod(slot.hz); // chip-select setup before the first edge
    spi.CR1 = kCr1Ssi | kCr1Spe;
    spi.CR1 = kCr1Ssi | kCr1Spe | kCr1Cstart;
}

void Master::stopStreams() noexcept
{
    const UnitInfo &info = *m_info;
    auto &spi = spiOf(info);
    spi.CFG1 = spi.CFG1 & ~(kCfg1Rxdmaen | kCfg1Txdmaen);
    (void)disableStream(streamOf(info.rx));
    (void)disableStream(streamOf(info.tx));
    clearStreamFlags(dmaOf(info), info.rx.index);
    clearStreamFlags(dmaOf(info), info.tx.index);
}

void Master::endActive(int32_t result) noexcept
{
    const UnitInfo &info = *m_info;
    auto &spi = spiOf(info);
    Slot &slot = m_slots[static_cast<size_t>(m_active)];
    spi.IFCR = kIfcrAll;
    spi.CR1 = kCr1Ssi; // SPE = 0
    stopStreams();
    csWrite(slot.cs_pin, true);
    slot.state = result == kOk ? State::Done : State::Failed;
    m_active = -1;
    startNext();
}

void Master::onSpi() noexcept
{
    if (!isOpen()) { return; }
    auto &spi = spiOf(*m_info);
    const uint32_t sr = spi.SR;
    if (m_active < 0 || (sr & kSrEot) == 0U) {
        spi.IFCR = kIfcrAll;
        if (m_active < 0) { spi.IER = 0; }
        return;
    }
    spi.IER = 0; // before SPE goes to 0 (ES0491 §2.21.3)
    auto &rx = streamOf(m_info->rx);
    bool drained = false;
    for (int i = 0; i < kRxDrainReads && !drained; ++i) { drained = rx.NDTR == 0U; }
    os::waitSckPeriod(m_slots[m_active].hz); // at least one SCK after EOT (ES0491 §2.21.5)
    if (!drained) { ++m_dma_errors; }
    endActive(drained ? kOk : kErrIo);
}

void Master::onDma() noexcept
{
    if (!isOpen()) { return; }
    const UnitInfo &info = *m_info;
    auto &dma = dmaOf(info);
    const uint32_t flags = streamFlags(dma, info.rx.index) | streamFlags(dma, info.tx.index);
    if ((flags & kDmaFlagTe) == 0U) {
        // Only TEIE is enabled; clear anything else.
        clearStreamFlags(dma, info.rx.index);
        clearStreamFlags(dma, info.tx.index);
        return;
    }
    ++m_dma_errors;
    if (m_active >= 0) {
        spiOf(info).IER = 0;
        endActive(kErrIo);
    } else {
        clearStreamFlags(dma, info.rx.index);
        clearStreamFlags(dma, info.tx.index);
    }
}

void spiIrq(uint8_t unit) noexcept
{
    if (unit <= kMaxUnitNumber && g_masters[unit] != nullptr) { g_masters[unit]->onSpi(); }
}

void dmaIrq(uint8_t dma, uint8_t stream) noexcept
{
    for (const auto &info : units()) {
        if (info.unit > kMaxUnitNumber || g_masters[info.unit] == nullptr) { continue; }
        if (info.dma_controller == dma && (info.rx.index == stream || info.tx.index == stream)) {
            g_masters[info.unit]->onDma();
            return;
        }
    }
}

} // namespace stm32_spi
