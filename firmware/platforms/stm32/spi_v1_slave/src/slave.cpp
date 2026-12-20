#include "stm32_spi_slave/slave.hpp"

#include "stm32_device.h"
#include "stm32_gpio/irq_mask.hpp"

namespace stm32_spi_slave {
namespace {

/// PRIMASK for a few dozen cycles: the task's buffer hand-offs and the error
/// interrupts, against the NSS interrupt.
using Masked = stm32_gpio::IrqMask;

/// A stream's EN reads 0 within a few AHB cycles of being cleared (RM0383
/// DMA stream disable); a bound keeps a stuck stream from hanging the
/// interrupt.
constexpr unsigned kStreamOffSpins = 1000;

/// The six-bit flag group of each stream in LISR/HISR (LIFCR/HIFCR): streams
/// 0-3 in the low registers, 4-7 in the high.
constexpr uint8_t kFlagShift[4] = {0, 6, 16, 22};
constexpr uint32_t kFlagFe = 1U << 0;
constexpr uint32_t kFlagDme = 1U << 2;
constexpr uint32_t kFlagTe = 1U << 3;
constexpr uint32_t kFlagsAll = 0x3DU; // FEIF, DMEIF, TEIF, HTIF, TCIF

volatile uint32_t &reg(uintptr_t address) { return *reinterpret_cast<volatile uint32_t *>(address); }

template <typename Regs> Regs *at(uintptr_t base) { return reinterpret_cast<Regs *>(base); }
SPI_TypeDef *spiOf(const UnitInfo &u) { return at<SPI_TypeDef>(u.spi); }
DMA_TypeDef *dmaOf(const UnitInfo &u) { return at<DMA_TypeDef>(u.dma); }

DMA_Stream_TypeDef *streamOf(const UnitInfo &u, uint8_t stream)
{
    return reinterpret_cast<DMA_Stream_TypeDef *>(u.dma + 0x10U + 0x18U * stream);
}

uint32_t streamFlags(const UnitInfo &u, uint8_t stream)
{
    const DMA_TypeDef *dma = dmaOf(u);
    const uint32_t isr = stream < 4U ? dma->LISR : dma->HISR;
    return (isr >> kFlagShift[stream % 4U]) & kFlagsAll;
}

void clearStreamFlags(const UnitInfo &u, uint8_t stream, uint32_t flags)
{
    DMA_TypeDef *dma = dmaOf(u);
    const uint32_t bits = (flags & kFlagsAll) << kFlagShift[stream % 4U];
    if (stream < 4U) {
        dma->LIFCR = bits;
    } else {
        dma->HIFCR = bits;
    }
}

/// A stream's buffer, length and control word (EN still clear), direct mode.
void program(DMA_Stream_TypeDef *s, volatile uint32_t &dr, const uint8_t *buffer, uint16_t length, uint32_t cr)
{
    s->FCR = 0U;
    s->PAR = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&dr));
    s->M0AR = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(buffer));
    s->NDTR = length;
    s->CR = cr;
}

void streamOff(DMA_Stream_TypeDef *s)
{
    s->CR = s->CR & ~DMA_SxCR_EN;
    for (unsigned i = 0; i < kStreamOffSpins && (s->CR & DMA_SxCR_EN) != 0U; ++i) {
    }
}

void enableIrq(int16_t irq, uint8_t priority)
{
    const auto n = static_cast<IRQn_Type>(irq);
    NVIC_SetPriority(n, priority);
    NVIC_ClearPendingIRQ(n);
    NVIC_EnableIRQ(n);
}

bool validPins(const Config &c)
{
    return stm32_gpio::isValid(c.nss) && stm32_gpio::isValid(c.sck) && stm32_gpio::isValid(c.miso) &&
           stm32_gpio::isValid(c.mosi);
}

} // namespace

int Slave::open(const Config &config)
{
    if (m_open) {
        return kErrBusy;
    }
    const UnitInfo *u = config.unit;
    const size_t capacity = config.tx[0].size();
    bool buffers_ok = capacity > 0U && capacity <= 0xFFFFU && capacity % 4U == 0U;
    for (size_t i = 0; i < 2U; ++i) {
        buffers_ok = buffers_ok && config.tx[i].size() == capacity && config.rx[i].size() == capacity &&
                     config.tx[i].data() != nullptr && config.rx[i].data() != nullptr;
    }
    if (u == nullptr || u->spi == 0U || u->dma == 0U || u->exti == 0U || u->syscfg == 0U || u->rx_stream > 7U ||
        u->tx_stream > 7U || u->rx_stream == u->tx_stream || u->channel > 7U || !validPins(config) ||
        config.mode > 3U || config.af > 15U || !buffers_ok || config.now_us == nullptr) {
        return kErrInvalidArg;
    }
    m_cfg = config;
    for (size_t i = 0; i < 2U; ++i) {
        for (uint8_t &b : m_cfg.tx[i]) {
            b = 0;
        }
        for (uint8_t &b : m_cfg.rx[i]) {
            b = 0;
        }
    }
    m_buffers = SlaveBuffers{};
    m_armed = false;
    m_writing = kNoBuffer;
    m_taken = kNoBuffer;
    m_resets = 0;

    {
        Masked masked;
        reg(u->rcc_dma_enable) = reg(u->rcc_dma_enable) | (1U << u->rcc_dma_bit);
        reg(u->rcc_syscfg_enable) = reg(u->rcc_syscfg_enable) | (1U << u->rcc_syscfg_bit);
        reg(u->rcc_enable) = reg(u->rcc_enable) | (1U << u->rcc_bit);
        const uint32_t on = reg(u->rcc_enable); // read back: the clock is on before the first access
        (void)on;
        reg(u->rcc_reset) = reg(u->rcc_reset) | (1U << u->rcc_bit);
        reg(u->rcc_reset) = reg(u->rcc_reset) & ~(1U << u->rcc_bit);
    }
    streamOff(streamOf(*u, u->rx_stream));
    streamOff(streamOf(*u, u->tx_stream));
    clearStreamFlags(*u, u->rx_stream, kFlagsAll);
    clearStreamFlags(*u, u->tx_stream, kFlagsAll);

    // A pull-up on NSS, so a floating line starts no exchange; MISO medium speed
    // keeps 10 MHz edges clean without excessive ringing on wire harnesses.
    stm32_gpio::setAlternate(config.nss, config.af, stm32_gpio::Pull::Up);
    stm32_gpio::setAlternate(config.sck, config.af, stm32_gpio::Pull::None);
    stm32_gpio::setAlternate(config.mosi, config.af, stm32_gpio::Pull::None);
    stm32_gpio::setAlternate(config.miso, config.af, stm32_gpio::Pull::None, stm32_gpio::Drive::PushPull,
                             stm32_gpio::Speed::Medium);

    // NSS on its EXTI line, both edges. The input stage stays on in AF mode.
    const uint8_t line = config.nss.number;
    {
        Masked masked;
        SYSCFG_TypeDef *syscfg = at<SYSCFG_TypeDef>(u->syscfg);
        const uint32_t shift = 4U * (line % 4U);
        syscfg->EXTICR[line / 4U] = (syscfg->EXTICR[line / 4U] & ~(0xFU << shift)) |
                                    (static_cast<uint32_t>(config.nss.port) << shift);
        EXTI_TypeDef *exti = at<EXTI_TypeDef>(u->exti);
        exti->RTSR = exti->RTSR | (1U << line);
        exti->FTSR = exti->FTSR | (1U << line);
        exti->PR = 1U << line;
        exti->IMR = exti->IMR | (1U << line);
        m_in_frame = !nssHigh();
    }
    // Open before the interrupts run: an NSS edge since PR was cleared above
    // runs the handler as soon as its line is enabled, and only an open
    // slave clears PR (a closed one would re-enter forever).
    m_open = true;
    enableIrq(u->rx_irq, kErrorIrqPriority);
    enableIrq(u->tx_irq, kErrorIrqPriority);
    enableIrq(u->spi_irq, kErrorIrqPriority);
    enableIrq(extiIrq(line), kNssIrqPriority);
    return 0;
}

bool Slave::nssHigh() const { return stm32_gpio::read(m_cfg.nss); }

std::span<uint8_t> Slave::beginReply()
{
    if (!m_open) {
        return {};
    }
    uint8_t i = kNoBuffer;
    {
        Masked masked;
        i = m_buffers.beginWrite();
    }
    m_writing = i;
    return i == kNoBuffer ? std::span<uint8_t>{} : m_cfg.tx[i];
}

void Slave::commitReply(size_t length)
{
    if (!m_open || m_writing == kNoBuffer) {
        return;
    }
    const size_t capacity = m_cfg.tx[0].size();
    const auto len = static_cast<uint16_t>(length == 0U || length > capacity ? capacity : length);
    Masked masked;
    m_buffers.commitWrite(m_writing, len);
    m_writing = kNoBuffer;
    if (m_in_frame || !nssHigh()) {
        return; // the exchange's end arms the newest reply
    }
    if (!m_armed) {
        const SlaveBuffers::Armed a = m_buffers.arm();
        if (a.tx != kNoBuffer) {
            armWith(a);
        }
        return;
    }
    // The exchange's end re-armed before the task built this reply (the
    // reply to that exchange), so swap it in now (D-17): the same reset and
    // arm as at a rising edge, while nothing is clocked. An edge whose
    // interrupt hasn't run yet, or bytes already clocked, leave it to that
    // rise, which arms this newest reply.
    if (idleSinceArm()) {
        const SlaveBuffers::Armed a = m_buffers.swapTx();
        if (a.tx != kNoBuffer) {
            (void)stop();
            armWith(a);
        }
    }
}

bool Slave::idleSinceArm()
{
    const UnitInfo &u = *m_cfg.unit;
    const bool edge_pending = (at<EXTI_TypeDef>(u.exti)->PR & (1U << m_cfg.nss.number)) != 0U;
    return !edge_pending && (streamOf(u, u.rx_stream)->NDTR & 0xFFFFU) == m_armed_length;
}

bool Slave::takeFrame(Frame &out)
{
    if (!m_open || m_taken != kNoBuffer) {
        return false;
    }
    SlaveBuffers::Frame f;
    {
        Masked masked;
        if (!m_buffers.take(f)) {
            return false;
        }
    }
    m_taken = f.rx;
    out.data = std::span<const uint8_t>(m_cfg.rx[f.rx].data(), f.length);
    out.end_us = f.end_us;
    return true;
}

void Slave::releaseFrame()
{
    if (m_taken == kNoBuffer) {
        return;
    }
    Masked masked;
    m_buffers.release(m_taken);
    m_taken = kNoBuffer;
}

uint32_t Slave::copyFalls(std::array<int64_t, kFallRing> &ring) const
{
    Masked masked;
    ring = m_falls;
    return m_fall_count;
}

void Slave::onNssInterrupt()
{
    if (!m_open) {
        return;
    }
    at<EXTI_TypeDef>(m_cfg.unit->exti)->PR = 1U << m_cfg.nss.number;
    const int64_t now = m_cfg.now_us();
    const bool low = !nssHigh();
    if (!m_in_frame) {
        if (low) {
            fall(now);
            return;
        }
        // NSS is high: either an idle/rising-edge glitch (no bytes clocked) or
        // a short frame whose fall and rise both happened before this ISR ran.
        const uint32_t left = streamOf(*m_cfg.unit, m_cfg.unit->rx_stream)->NDTR & 0xFFFFU;
        if (m_armed && left < m_armed_length) {
            fall(now);
            rise(now);
        }
        return;
    }
    if (!low) {
        rise(now);
    }
    // If m_in_frame && low, NSS is still low: a falling-edge bounce or SCK
    // crosstalk triggered EXTI mid-frame. Leave the active transfer alone and
    // wait for the real rising edge.
}

void Slave::fall(int64_t now)
{
    m_in_frame = true;
    m_falls[m_fall_count % kFallRing] = now;
    ++m_fall_count;
    count(Counter::NssFalls);
    if (!m_armed) {
        // Nothing to clock out or into: a lost cycle (no reply yet, or the
        // re-arm after the last exchange hasn't run).
        count(Counter::NotArmed);
        m_frame_valid = false;
    }
}

void Slave::rise(int64_t now)
{
    m_in_frame = false;
    if (!m_armed) {
        const SlaveBuffers::Armed a = m_buffers.arm();
        if (a.tx != kNoBuffer) {
            armWith(a);
        }
        return;
    }
    const uint16_t received = stop();
    const bool valid = m_frame_valid;
    const SlaveBuffers::Finish f = m_buffers.finish(received, now, valid);
    m_armed = false;
    if (valid && received > 0U) {
        count(Counter::Transfers);
    }
    if (f.overrun) {
        count(Counter::RxOverrun);
    }
    if (f.next.tx != kNoBuffer) {
        armWith(f.next);
    }
    if (f.handed && m_cfg.on_frame != nullptr) {
        m_cfg.on_frame(m_cfg.ctx);
    }
}

uint16_t Slave::stop()
{
    const UnitInfo &u = *m_cfg.unit;
    SPI_TypeDef *spi = spiOf(u);
    DMA_Stream_TypeDef *rx = streamOf(u, u.rx_stream);
    DMA_Stream_TypeDef *tx = streamOf(u, u.tx_stream);
    spi->CR1 = spi->CR1 & ~SPI_CR1_SPE;
    streamOff(rx);
    streamOff(tx);
    const uint32_t left = rx->NDTR & 0xFFFFU;
    const uint16_t received = left >= m_armed_length ? 0U : static_cast<uint16_t>(m_armed_length - left);
    // Everything back to reset: no half byte, flag or FIFO byte carries over.
    reg(u.rcc_reset) = reg(u.rcc_reset) | (1U << u.rcc_bit);
    reg(u.rcc_reset) = reg(u.rcc_reset) & ~(1U << u.rcc_bit);
    ++m_resets;
    clearStreamFlags(u, u.rx_stream, kFlagsAll);
    clearStreamFlags(u, u.tx_stream, kFlagsAll);
    return received;
}

void Slave::armWith(const SlaveBuffers::Armed &a)
{
    const UnitInfo &u = *m_cfg.unit;
    SPI_TypeDef *spi = spiOf(u);
    DMA_Stream_TypeDef *rx = streamOf(u, u.rx_stream);
    DMA_Stream_TypeDef *tx = streamOf(u, u.tx_stream);
    m_armed_length = a.length;
    const uint32_t common = (static_cast<uint32_t>(u.channel) << DMA_SxCR_CHSEL_Pos) | DMA_SxCR_PL | DMA_SxCR_MINC |
                            DMA_SxCR_TEIE | DMA_SxCR_DMEIE;

    spi->CR1 = 0U;
    spi->CR2 = 0U;
    streamOff(rx);
    streamOff(tx);
    clearStreamFlags(u, u.rx_stream, kFlagsAll);
    clearStreamFlags(u, u.tx_stream, kFlagsAll);
    program(rx, spi->DR, m_cfg.rx[a.rx].data(), a.length, common);                  // peripheral to memory
    program(tx, spi->DR, m_cfg.tx[a.tx].data(), a.length, common | DMA_SxCR_DIR_0); // memory to peripheral

    // RM0383 SPI with DMA: RXDMAEN, the streams, TXDMAEN (TXE pulls the first
    // byte into DR at once), then SPE. Slave, 8-bit, hardware NSS.
    spi->CR1 = ((m_cfg.mode & 2U) != 0U ? SPI_CR1_CPOL : 0U) | ((m_cfg.mode & 1U) != 0U ? SPI_CR1_CPHA : 0U);
    spi->CR2 = SPI_CR2_RXDMAEN | SPI_CR2_ERRIE;
    rx->CR = rx->CR | DMA_SxCR_EN;
    tx->CR = tx->CR | DMA_SxCR_EN;
    spi->CR2 = spi->CR2 | SPI_CR2_TXDMAEN;
    spi->CR1 = spi->CR1 | SPI_CR1_SPE;
    m_armed = true;
    m_frame_valid = true;
    if (!nssHigh()) {
        // The master clocked before the arm finished: this frame is lost.
        count(Counter::NotArmed);
        m_frame_valid = false;
    }
}

void Slave::onDmaInterrupt()
{
    if (!m_open) {
        return;
    }
    Masked masked;
    const UnitInfo &u = *m_cfg.unit;
    for (const uint8_t stream : {u.rx_stream, u.tx_stream}) {
        const uint32_t flags = streamFlags(u, stream);
        if ((flags & (kFlagTe | kFlagDme)) != 0U) {
            count(Counter::DmaErr);
            m_frame_valid = false; // the next rise re-arms everything
        }
        clearStreamFlags(u, stream, flags & (kFlagTe | kFlagDme | kFlagFe));
    }
}

void Slave::onSpiInterrupt()
{
    if (!m_open) {
        return;
    }
    Masked masked;
    SPI_TypeDef *spi = spiOf(*m_cfg.unit);
    const uint32_t sr = spi->SR;
    if ((sr & SPI_SR_OVR) != 0U) {
        const uint32_t dr = spi->DR; // DR then SR clears OVR
        const uint32_t sr_again = spi->SR;
        (void)dr;
        (void)sr_again;
    }
    if ((sr & SPI_SR_MODF) != 0U) {
        spi->CR1 = spi->CR1; // SR then a CR1 write clears MODF
    }
    if ((sr & (SPI_SR_OVR | SPI_SR_MODF)) != 0U) {
        count(Counter::SpiErr);
        m_frame_valid = false;
        // One count per exchange: the next rise resets the SPI.
        spi->CR2 = spi->CR2 & ~SPI_CR2_ERRIE;
    }
}

} // namespace stm32_spi_slave
