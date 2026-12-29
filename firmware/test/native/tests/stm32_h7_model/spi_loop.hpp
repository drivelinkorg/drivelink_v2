#pragma once
// An SPI bus with MOSI wired to MISO for the H723 model.
#include <cstddef>
#include <cstdint>

#include "stm32_spi/master.hpp"
#include "stm32_spi/spi_regs.hpp"
#include "stm32h7xx.h"

namespace h7_model {

/// The hardware finishes SPIn's transfer: TX looped back into RX (each byte
/// + `add`), the stream counts at 0, EOT raised, then the interrupt. `buffer_at`
/// gives the buffer behind a stream's 32-bit address.
inline void loopBack(uint8_t unit, size_t rx_stream, size_t tx_stream, uint8_t *(*buffer_at)(uint32_t), uint8_t add,
                     bool drained = true)
{
    using namespace stm32_spi::regs;
    auto &rx = chip.stream[rx_stream];
    auto &tx = chip.stream[tx_stream];
    REQUIRE((rx.CR.value & kDmaEn) != 0U);
    REQUIRE((tx.CR.value & kDmaEn) != 0U);
    uint8_t *in = buffer_at(rx.M0AR.value);
    const uint8_t *out = buffer_at(tx.M0AR.value);
    REQUIRE(in != nullptr);
    REQUIRE(out != nullptr);
    for (uint32_t i = 0; i < tx.NDTR.value; ++i) { in[i] = static_cast<uint8_t>(out[i] + add); }
    tx.NDTR.value = 0;
    tx.CR.value &= ~kDmaEn;
    if (drained) {
        rx.NDTR.value = 0;
        rx.CR.value &= ~kDmaEn;
    }
    chip.spi[unit - 1U].SR |= kSrEot | kSrTxtf;
    stm32_spi::spiIrq(unit);
}

} // namespace h7_model
