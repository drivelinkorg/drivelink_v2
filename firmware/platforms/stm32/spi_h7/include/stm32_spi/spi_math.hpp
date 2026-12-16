#pragma once

#include <cstdint>

/// SPI (H7 IP) clock divider (pure, host-testable). CFG1.MBR divides the
/// kernel clock by 2^(MBR + 1): /2 up to /256 (RM0468).
namespace stm32_spi {

struct Divider {
    bool valid = false;
    uint8_t mbr = 0;  ///< CFG1.MBR, 0..7
    uint32_t hz = 0;  ///< the SCK rate it gives
};

/// The fastest SCK not above `max_hz`: the divider rounds down the rate, so
/// 10 MHz from an 80 MHz kernel clock is /8 and 11 MHz is still /8.
/// Invalid when either clock is 0 or even /256 is too fast.
Divider spiDivider(uint32_t kernel_hz, uint32_t max_hz) noexcept;

/// CFG2 CPOL and CPHA from the SPI mode 0..3 (mode bit 1 is CPOL, bit 0 CPHA).
inline constexpr bool validMode(uint8_t mode) noexcept { return mode <= 3U; }

} // namespace stm32_spi
