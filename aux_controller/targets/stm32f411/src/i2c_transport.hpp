#pragma once

// The F411 aux's I2C transport (design §5.7, D-18, D-19): the runtime's
// Transport over the platform's I2C v1 target (firmware/platforms/stm32/
// i2c_v1_slave/) on I2C2, PB10 SCL and PB3 SDA, at the board's node id.
//
// - Two static TX and two RX buffers of the link's longest transfer. The
//   interrupts hand each request over at the read-address match, send the
//   newest reply the link task committed from its first byte, then zeros, and
//   reset I2C2 at the end of every transfer addressed to it.
// - service(): each handed request to LinkSlave::onTransfer() with its
//   exchange start (aux_common::i2cExchangeStart() from the first request
//   byte and the match, at the board's clock; `start_fallback` when it falls
//   back to the match), then the next reply into the TX buffer not in flight,
//   then the stuck-bus check (D-19, at every wake).
// - replyChanged(): the same reply load, so the watchdog latch goes out at the
//   next read.
// - Counters for `aux driver:`: requests, partial, rx_overflow, rx_overrun,
//   bus_release, berr, arlo, ovr, resets, start_fallback, reply_busy.

#include <array>
#include <atomic>
#include <cstdint>
#include <span>

#include "aux_f411/f411_board.hpp"
#include "core_os/types.hpp"
#include "drivelink/aux_common/transfer.hpp"
#include "drivelink/aux_runtime/transport.hpp"
#include "stm32_i2c_slave/slave.hpp"

namespace aux_f411 {

class I2cTransport final : public drivelink::aux_runtime::Transport {
public:
    /// Every request and reply fits: LinkSlave never asks more.
    static constexpr size_t kBufferBytes = drivelink::aux_common::kMaxTransferBytes;

    /// `pclk_hz`: I2C2's APB1 clock (CR2.FREQ).
    I2cTransport(const I2cPins &pins, uint32_t pclk_hz) : m_pins(pins), m_pclk_hz(pclk_hz) {}

    core_os::Err start(drivelink::aux_common::LinkSlave &slave, drivelink::aux_runtime::Wake &wake) override;
    void service(int64_t now_us) override;
    void replyChanged(int64_t now_us) override;
    std::span<const drivelink::aux_runtime::NamedCounter> counters() const override { return m_named; }

    /// The vector handlers' target (src/i2c_transport.cpp): one of the
    /// driver's interrupt entries on the transport that started.
    static void onIrq(void (stm32_i2c_slave::Slave::*entry)());

private:
    static constexpr size_t kDriverCounters = stm32_i2c_slave::kCounterNames.size();
    static constexpr size_t kCounters = kDriverCounters + 2U;

    void loadReply();
    static void requestReady(void *ctx);

    I2cPins m_pins;
    uint32_t m_pclk_hz;
    drivelink::aux_common::LinkSlave *m_slave = nullptr;
    drivelink::aux_runtime::Wake *m_wake = nullptr;
    stm32_i2c_slave::Slave m_driver;

    std::atomic<uint32_t> m_start_fallback{0};
    std::atomic<uint32_t> m_reply_busy{0};
    /// The driver's counters in its order, then the transport's two.
    std::array<drivelink::aux_runtime::NamedCounter, kCounters> m_named = namedCounters();
    std::array<drivelink::aux_runtime::NamedCounter, kCounters> namedCounters() const;
};

} // namespace aux_f411
