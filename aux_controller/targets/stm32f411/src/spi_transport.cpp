#include "spi_transport.hpp"

#include "core_os/clock.hpp"
#include "drivelink/aux_common/exchange_start.hpp"
#include "drivelink/aux_runtime/schedule.hpp"

namespace aux_f411 {
namespace {

/// The driver's buffers: static, reachable by DMA1 (all F411 SRAM is).
alignas(4) std::array<std::array<uint8_t, SpiTransport::kBufferBytes>, 2> s_tx{};
alignas(4) std::array<std::array<uint8_t, SpiTransport::kBufferBytes>, 2> s_rx{};

/// The one transport the vector handlers serve (set by start()).
std::atomic<SpiTransport *> s_active{nullptr};
stm32_spi_slave::Slave *s_driver = nullptr;

int64_t nowUs() { return core_os::nowUs(); }

} // namespace

void SpiTransport::frameReady(void *ctx)
{
    static_cast<SpiTransport *>(ctx)->m_wake->fromIsr();
}

core_os::Err SpiTransport::start(drivelink::aux_common::LinkSlave &slave, drivelink::aux_runtime::Wake &wake)
{
    const stm32_spi_slave::UnitInfo *unit = stm32_spi_slave::findUnit(m_pins.unit);
    if (unit == nullptr || s_active.load(std::memory_order_acquire) != nullptr) {
        return stm32_spi_slave::kErrInvalidArg;
    }
    m_slave = &slave;
    m_wake = &wake;
    stm32_spi_slave::Config config;
    config.unit = unit;
    config.nss = stm32_gpio::fromCode(m_pins.nss);
    config.sck = stm32_gpio::fromCode(m_pins.sck);
    config.miso = stm32_gpio::fromCode(m_pins.miso);
    config.mosi = stm32_gpio::fromCode(m_pins.mosi);
    config.af = m_pins.af;
    config.mode = m_pins.mode;
    config.tx = {std::span<uint8_t>(s_tx[0]), std::span<uint8_t>(s_tx[1])};
    config.rx = {std::span<uint8_t>(s_rx[0]), std::span<uint8_t>(s_rx[1])};
    config.now_us = nowUs;
    config.on_frame = frameReady;
    config.ctx = this;
    s_driver = &m_driver;
    s_active.store(this, std::memory_order_release);
    const int err = m_driver.open(config);
    if (err != 0) {
        s_active.store(nullptr, std::memory_order_release);
        s_driver = nullptr;
        return err;
    }
    loadReply(); // the first reply arms the slave
    return core_os::kOk;
}

void SpiTransport::loadReply()
{
    const drivelink::aux_common::PreparedReply reply = m_slave->preparedReply();
    const std::span<uint8_t> buffer = m_driver.beginReply();
    if (buffer.empty()) {
        m_reply_busy.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    m_driver.commitReply(stm32_spi_slave::fillTx(buffer, reply.tx, reply.rx_capacity));
}

void SpiTransport::service(int64_t now_us)
{
    stm32_spi_slave::Frame frame;
    bool any = false;
    while (m_driver.takeFrame(frame)) {
        any = true;
        std::array<int64_t, stm32_spi_slave::kFallRing> falls{};
        const uint32_t count = m_driver.copyFalls(falls);
        int64_t start = 0;
        const bool have_start = drivelink::aux_common::latestEdgeAtOrBefore(falls, count, frame.end_us, start);
        if (!have_start) {
            m_no_edge.fetch_add(1, std::memory_order_relaxed);
        }
        m_slave->onTransfer(frame.data, drivelink::aux_runtime::linkTime(start), have_start,
                            drivelink::aux_runtime::linkTime(now_us));
        m_driver.releaseFrame();
    }
    if (any) {
        loadReply();
    }
}

void SpiTransport::replyChanged(int64_t /*now_us*/) { loadReply(); }

void SpiTransport::nssIrq()
{
    if (s_driver != nullptr) {
        s_driver->onNssInterrupt();
    }
}

void SpiTransport::dmaIrq()
{
    if (s_driver != nullptr) {
        s_driver->onDmaInterrupt();
    }
}

void SpiTransport::spiIrq()
{
    if (s_driver != nullptr) {
        s_driver->onSpiInterrupt();
    }
}

} // namespace aux_f411

// SPI2's vectors (startup.s names them weak). Lines 10-15 share EXTI15_10;
// only NSS (line 12) is enabled there.
extern "C" void EXTI15_10_IRQHandler() { aux_f411::SpiTransport::nssIrq(); }
extern "C" void DMA1_Stream3_IRQHandler() { aux_f411::SpiTransport::dmaIrq(); }
extern "C" void DMA1_Stream4_IRQHandler() { aux_f411::SpiTransport::dmaIrq(); }
extern "C" void SPI2_IRQHandler() { aux_f411::SpiTransport::spiIrq(); }
