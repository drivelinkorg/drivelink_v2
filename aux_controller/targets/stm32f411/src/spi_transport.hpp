#pragma once

// The F411 aux's SPI transport (design §5.7, aux_controller/D-17): LinkSlave's transfers
// over the platform's SPI v1 slave (firmware/platforms/stm32/spi_v1_slave/)
// on SPI2 with DMA1 streams 3 (RX) and 4 (TX).
//
// - Two static TX and two RX buffers of the link's largest
//   PreparedReply::rx_capacity. The interrupts reset and re-arm the slave at
//   every rising NSS edge with the newest reply the link task prepared.
// - service(): each finished frame to LinkSlave::onTransfer() with its
//   exchange start (the latest NSS fall at or before its end, aux_common's
//   match), then the next reply into the TX buffer not in flight; the slave
//   swaps it in between exchanges, so it goes out in the next exchange.
// - replyChanged(): the same reply load between exchanges, so the watchdog
//   latch goes out at the next exchange (no stale reply, unlike the S3's
//   queued transaction).
// - Counters for `aux driver:`: transfers, nss_falls, not_armed, rx_overrun,
//   dma_err, spi_err, no_edge, reply_busy.

#include <array>
#include <atomic>
#include <cstdint>
#include <span>

#include "aux_f411/f411_board.hpp"
#include "drivelink/aux_common/link_slave.hpp"
#include "drivelink/aux_common/transfer.hpp"
#include "drivelink/aux_runtime/snapshot.hpp"
#include "stm32_spi_slave/slave.hpp"
#include "transport_glue.hpp"

namespace aux_f411 {

class SpiTransport final {
public:
    /// Every reply and request fits: LinkSlave never asks more (the link's
    /// longest packed transfer, a multiple of 4).
    static constexpr size_t kBufferBytes = drivelink::aux_common::kMaxTransferBytes;
    static_assert(kBufferBytes % 4U == 0U);

    explicit SpiTransport(const SpiPins &pins) : m_pins(pins) {}

    SpiTransport(const SpiTransport &) = delete;
    SpiTransport &operator=(const SpiTransport &) = delete;

    std::span<const drivelink::aux_runtime::NamedCounter> counters() const { return m_named; }
    /// Set SPI2 up with the slave's prepared reply loaded; `hooks.ready`
    /// runs from the interrupt at each finished frame. 0, or the driver's error.
    int start(drivelink::aux_common::LinkSlave &slave, const LinkHooks &hooks);
    void service(int64_t now_us);
    void replyChanged(int64_t now_us);

private:
    void loadReply();

    SpiPins m_pins;
    drivelink::aux_common::LinkSlave *m_slave = nullptr;
    stm32_spi_slave::Slave m_driver;

    std::atomic<uint32_t> m_no_edge{0};
    std::atomic<uint32_t> m_reply_busy{0};
    /// The driver's six counters in its order, then the transport's two.
    std::array<drivelink::aux_runtime::NamedCounter, 8> m_named =
        namedCounters<stm32_spi_slave::Counter>(m_driver, stm32_spi_slave::kCounterNames,
                                                std::array<drivelink::aux_runtime::NamedCounter, 2>{
                                                    {{"no_edge", &m_no_edge}, {"reply_busy", &m_reply_busy}}});
};

} // namespace aux_f411
