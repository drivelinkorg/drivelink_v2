#pragma once

#include <cstdint>
#include <memory>

#include "drivelink/link.hpp"

namespace target_stm32h723 {

struct UartLinkStats {
    uint32_t overruns = 0u;       ///< the RXFIFO overflowed: the interrupt was late
    uint32_t ring_overflows = 0u; ///< bytes dropped on a full RX ring: the link's reader was late
    uint32_t line_errors = 0u;    ///< framing, noise or parity errors
};

/// `startUartLink()`'s refusals, as core_os errors (the littlefs numbering
/// the H723 uses): the pins name no common UART, or the driver refused.
inline constexpr int32_t kUartLinkNoUnit = -22;

/// The host link on a UART (M14, multi_controller/D-169): TX on `tx_pin`, RX on `rx_pin`
/// (hwcaps codes, joined by one USART/UART unit, as `isValidUartLink()`
/// checked), 8N1 at `baud` bit/s. nullptr with `err` set when the pins share
/// no unit or the driver refuses the unit or the rate. One link at a time;
/// the pins go back to analog when it is destroyed.
std::unique_ptr<drivelink::link::ByteTransport> startUartLink(uint8_t tx_pin, uint8_t rx_pin, uint32_t baud,
                                                              int32_t& err);

/// The open UART link's error counts (zero when the link is not UART).
UartLinkStats uartLinkStats();

} // namespace target_stm32h723
