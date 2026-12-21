#pragma once

// The F411 aux's I2C transport (design §5.7, aux_controller/D-18, aux_controller/D-19): LinkSlave's
// transfers over the platform's I2C v1 target (firmware/platforms/stm32/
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
//   then the stuck-bus check (aux_controller/D-19, at every wake).
// - replyChanged(): the same reply load, so the watchdog latch goes out at the
//   next read.
// - Counters for `aux driver:`: requests, partial, rx_overflow, rx_overrun,
//   bus_release, berr, arlo, ovr, resets, start_fallback, reply_busy.

#include <array>
#include <atomic>
#include <cstdint>
#include <span>

#include "aux_f411/f411_board.hpp"
#include "drivelink/aux_common/link_slave.hpp"
#include "drivelink/aux_common/transfer.hpp"
#include "drivelink/aux_runtime/snapshot.hpp"
#include "stm32_i2c_slave/slave.hpp"
#include "transport_glue.hpp"

namespace aux_f411 {

class I2cTransport final {
public:
    /// Every request and reply fits: LinkSlave never asks more.
    static constexpr size_t kBufferBytes = drivelink::aux_common::kMaxTransferBytes;

    /// `pclk_hz`: I2C2's APB1 clock (CR2.FREQ).
    I2cTransport(const I2cPins &pins, uint32_t pclk_hz) : m_pins(pins), m_pclk_hz(pclk_hz) {}

    I2cTransport(const I2cTransport &) = delete;
    I2cTransport &operator=(const I2cTransport &) = delete;

    std::span<const drivelink::aux_runtime::NamedCounter> counters() const { return m_named; }
    /// Set I2C2 up at the slave's node id with its prepared reply loaded;
    /// `hooks.ready` runs from the interrupt at each handed request. 0, or
    /// the driver's error.
    int start(drivelink::aux_common::LinkSlave &slave, const LinkHooks &hooks);
    /// Also the stuck-bus check (aux_controller/D-19), at every wake.
    void service(int64_t now_us);
    void replyChanged(int64_t now_us);

private:
    void loadReply();

    drivelink::aux_common::LinkSlave *m_slave = nullptr;
    I2cPins m_pins;
    uint32_t m_pclk_hz;
    stm32_i2c_slave::Slave m_driver;

    std::atomic<uint32_t> m_reply_busy{0};
    std::atomic<uint32_t> m_start_fallback{0};
    /// The driver's counters in its order, then the transport's two.
    std::array<drivelink::aux_runtime::NamedCounter, stm32_i2c_slave::kCounterNames.size() + 2U> m_named =
        namedCounters<stm32_i2c_slave::Counter>(m_driver, stm32_i2c_slave::kCounterNames,
                                                std::array<drivelink::aux_runtime::NamedCounter, 2>{
                                                    {{"start_fallback", &m_start_fallback},
                                                     {"reply_busy", &m_reply_busy}}});
};

} // namespace aux_f411
