#pragma once

#include <cstdint>

/// STM32 USART baud arithmetic (RM0468 "USART baud rate generation"): pure,
/// with no CMSIS or OS header, so the native tests check it.
///
/// The driver runs 16x oversampling (OVER8 = 0) with the prescaler at 1, so
/// BRR = kernel / baud, rounded to the nearest, and BRR must be at least 16
/// (RM0468: BRR >= 16 with OVER16). The register is 16 bits.
namespace stm32_usart {

/// The largest error the driver accepts between the asked and the generated
/// rate: 2%, in parts per million. 8N1 tolerates about 3.75% in all, split
/// between the two ends.
inline constexpr uint32_t kMaxBaudErrorPpm = 20'000;

inline constexpr uint32_t kMinBrr = 16;
inline constexpr uint32_t kMaxBrr = 0xFFFF;

struct BaudSetting {
    uint32_t brr = 0;         ///< the BRR value
    uint32_t actual_baud = 0; ///< kernel / brr
    uint32_t error_ppm = 0;   ///< |actual - baud| / baud
    bool ok = false;          ///< BRR in range and the error within kMaxBaudErrorPpm
};

constexpr BaudSetting usartBaud(uint32_t kernel_hz, uint32_t baud) noexcept
{
    BaudSetting out;
    if (kernel_hz == 0U || baud == 0U) {
        return out;
    }
    const uint64_t brr = (static_cast<uint64_t>(kernel_hz) + (baud / 2U)) / baud;
    if (brr < kMinBrr || brr > kMaxBrr) {
        return out;
    }
    out.brr = static_cast<uint32_t>(brr);
    out.actual_baud = kernel_hz / out.brr;
    const uint64_t exact = kernel_hz;
    const uint64_t made = brr * baud; // the rate error is the BRR error
    const uint64_t diff = made > exact ? made - exact : exact - made;
    out.error_ppm = static_cast<uint32_t>((diff * 1'000'000U + (exact / 2U)) / exact);
    out.ok = out.error_ppm <= kMaxBaudErrorPpm;
    return out;
}

/// The receiver timeout, in bit times after the last stop bit (RTOR.RTO):
/// two 8N1 characters, so a burst's tail wakes the reader once the line is
/// quiet without waiting for the FIFO threshold.
inline constexpr uint32_t kRxTimeoutBits = 20;

} // namespace stm32_usart
