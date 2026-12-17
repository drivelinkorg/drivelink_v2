// SPI clock divider (see stm32_spi/spi_math.hpp).
#include "stm32_spi/spi_math.hpp"

namespace stm32_spi {

Divider spiDivider(uint32_t kernel_hz, uint32_t max_hz) noexcept
{
    Divider out{};
    if (kernel_hz == 0U || max_hz == 0U) { return out; }
    for (uint8_t mbr = 0; mbr <= 7U; ++mbr) {
        const uint32_t hz = kernel_hz >> (mbr + 1U);
        if (hz <= max_hz) {
            out.valid = hz != 0U;
            out.mbr = mbr;
            out.hz = hz;
            return out;
        }
    }
    return out;
}

} // namespace stm32_spi
