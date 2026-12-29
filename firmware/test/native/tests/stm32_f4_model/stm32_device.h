#pragma once
// The F411 with hardware rules: ST's stm32f411xe.h as tests/stm32_f4_shim gives
// it, but with register blocks for the SPI, the DMA and the timers that call the model
// (model.cpp) on a read or write. Their layout is checked against ST's.
#define SPI_TypeDef StSpiRegs
#define DMA_TypeDef StDmaRegs
#define DMA_Stream_TypeDef StDmaStreamRegs
#define TIM_TypeDef StTimRegs
#include "../stm32_f4_shim/stm32_device.h"
#undef SPI_TypeDef
#undef DMA_TypeDef
#undef DMA_Stream_TypeDef
#undef TIM_TypeDef

#include <array>
#include <cstddef>

#include "../stm32_model/blocks.hpp"

namespace f4_model {
enum class SpiReg : uint8_t { Cr1, Cr2 };
void onRead(const void *reg, SpiReg which);
void onWrite(void *reg, SpiReg which, uint32_t value);
} // namespace f4_model

/// SR and DR are plain words: the driver takes DR's address for the DMA.
struct SPI_TypeDef {
    HookedReg<f4_model::SpiReg::Cr1> CR1;
    HookedReg<f4_model::SpiReg::Cr2> CR2;
    uint32_t SR = 0;
    uint32_t DR = 0;
    uint32_t CRCPR = 0;
    uint32_t RXCRCR = 0;
    uint32_t TXCRCR = 0;
    uint32_t I2SCFGR = 0;
    uint32_t I2SPR = 0;
};

static_assert(sizeof(SPI_TypeDef) == sizeof(StSpiRegs) && offsetof(SPI_TypeDef, CR2) == offsetof(StSpiRegs, CR2) &&
              offsetof(SPI_TypeDef, SR) == offsetof(StSpiRegs, SR) && offsetof(SPI_TypeDef, DR) == offsetof(StSpiRegs, DR));
static_assert(sizeof(DMA_TypeDef) == sizeof(StDmaRegs) && offsetof(DMA_TypeDef, HISR) == offsetof(StDmaRegs, HISR) &&
              offsetof(DMA_TypeDef, LIFCR) == offsetof(StDmaRegs, LIFCR) &&
              offsetof(DMA_TypeDef, HIFCR) == offsetof(StDmaRegs, HIFCR));
static_assert(sizeof(DMA_Stream_TypeDef) == sizeof(StDmaStreamRegs) &&
              offsetof(DMA_Stream_TypeDef, NDTR) == offsetof(StDmaStreamRegs, NDTR) &&
              offsetof(DMA_Stream_TypeDef, PAR) == offsetof(StDmaStreamRegs, PAR) &&
              offsetof(DMA_Stream_TypeDef, M0AR) == offsetof(StDmaStreamRegs, M0AR) &&
              offsetof(DMA_Stream_TypeDef, FCR) == offsetof(StDmaStreamRegs, FCR));
static_assert(sizeof(TIM_TypeDef) == sizeof(StTimRegs) && offsetof(TIM_TypeDef, SMCR) == offsetof(StTimRegs, SMCR) &&
              offsetof(TIM_TypeDef, SR) == offsetof(StTimRegs, SR) && offsetof(TIM_TypeDef, EGR) == offsetof(StTimRegs, EGR) &&
              offsetof(TIM_TypeDef, CCMR1) == offsetof(StTimRegs, CCMR1) &&
              offsetof(TIM_TypeDef, CCER) == offsetof(StTimRegs, CCER) && offsetof(TIM_TypeDef, CNT) == offsetof(StTimRegs, CNT) &&
              offsetof(TIM_TypeDef, PSC) == offsetof(StTimRegs, PSC) && offsetof(TIM_TypeDef, ARR) == offsetof(StTimRegs, ARR) &&
              offsetof(TIM_TypeDef, CCR1) == offsetof(StTimRegs, CCR1) &&
              offsetof(TIM_TypeDef, CCR4) == offsetof(StTimRegs, CCR4) &&
              offsetof(TIM_TypeDef, BDTR) == offsetof(StTimRegs, BDTR));

namespace f4_model {

/// A DMA controller's registers and its eight streams, laid out as on the chip.
struct DmaBlock {
    DMA_TypeDef regs;
    std::array<DMA_Stream_TypeDef, 8> streams;
};
static_assert(offsetof(DmaBlock, streams) == DMA1_Stream0_BASE - DMA1_BASE);

/// The hooked blocks, each at its unit number less one.
struct Chip {
    std::array<SPI_TypeDef, 5> spi;
    std::array<DmaBlock, 2> dma;
    std::array<TIM_TypeDef, 11> tim;
};
extern Chip chip;

/// A fixture's chip: at reset, and at the end of the case checked for broken
/// rules. The RCC is the test's own `f4_shim::rcc`.
class Session {
public:
    Session();
    ~Session();
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;
};

/// Looks at the plain registers now; a case that takes a breach of one calls it first.
void sync();

} // namespace f4_model
