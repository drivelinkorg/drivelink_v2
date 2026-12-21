// The STM32H72x/73x SPI units the driver supports, with their fixed DMA
// stream pairs: SPI1-4 on DMA1 streams 0-7 (RX on the even stream), SPI5 on
// DMA2 streams 0-1. DMAMUX1 request ids are RM0468's DMAMUX1 table (checked
// against ST's stm32h7xx_hal_dma.h, design §19). SPI6 sits on the BDMA in
// D3 and isn't listed, so the driver refuses it (multi_controller/D-164).
#include "stm32_spi/master.hpp"
#include "stm32_spi/spi_regs.hpp"
#include "stm32h7xx.h"

namespace stm32_spi {
namespace {

using namespace regs;

static_assert(kCr1Spe == SPI_CR1_SPE);
static_assert(kCr1Cstart == SPI_CR1_CSTART);
static_assert(kCr1Ssi == SPI_CR1_SSI);
static_assert(kCfg1DsizePos == SPI_CFG1_DSIZE_Pos);
static_assert(kCfg1FthlvPos == SPI_CFG1_FTHLV_Pos);
static_assert(kCfg1Rxdmaen == SPI_CFG1_RXDMAEN);
static_assert(kCfg1Txdmaen == SPI_CFG1_TXDMAEN);
static_assert(kCfg1CrcsizePos == SPI_CFG1_CRCSIZE_Pos);
static_assert(kCfg1MbrPos == SPI_CFG1_MBR_Pos);
static_assert(kCfg2Master == SPI_CFG2_MASTER);
static_assert(kCfg2Cpha == SPI_CFG2_CPHA);
static_assert(kCfg2Cpol == SPI_CFG2_CPOL);
static_assert(kCfg2Ssm == SPI_CFG2_SSM);
static_assert(kCfg2Afcntr == SPI_CFG2_AFCNTR);
static_assert(kIerEotie == SPI_IER_EOTIE);
static_assert(kSrEot == SPI_SR_EOT);
static_assert(kSrTxtf == SPI_SR_TXTF);
static_assert(kIfcrEotc == SPI_IFCR_EOTC);
static_assert(kIfcrTxtfc == SPI_IFCR_TXTFC);
static_assert(kIfcrAll == (SPI_IFCR_EOTC | SPI_IFCR_TXTFC | SPI_IFCR_UDRC | SPI_IFCR_OVRC | SPI_IFCR_CRCEC |
                           SPI_IFCR_TIFREC | SPI_IFCR_MODFC | SPI_IFCR_TSERFC | SPI_IFCR_SUSPC));
static_assert(kTsizeMax == (SPI_CR2_TSIZE >> SPI_CR2_TSIZE_Pos));
static_assert(kDmaEn == DMA_SxCR_EN);
static_assert(kDmaTeie == DMA_SxCR_TEIE);
static_assert(kDmaDirMemToPeriph == DMA_SxCR_DIR_0);
static_assert(kDmaMinc == DMA_SxCR_MINC);
static_assert(kDmaPlHigh == DMA_SxCR_PL_1);
static_assert(kDmaFlagShift[1] == DMA_LISR_FEIF1_Pos && kDmaFlagShift[2] == DMA_LISR_FEIF2_Pos &&
              kDmaFlagShift[3] == DMA_LISR_FEIF3_Pos);
static_assert(kDmaFlagsAll == (DMA_LISR_FEIF0 | DMA_LISR_DMEIF0 | DMA_LISR_TEIF0 | DMA_LISR_HTIF0 | DMA_LISR_TCIF0));
static_assert(kDmaFlagTe == DMA_LISR_TEIF0);
static_assert(RCC_AHB1ENR_DMA1EN_Pos == 0U && RCC_AHB1ENR_DMA2EN_Pos == 1U);
static_assert(RCC_APB1LENR_SPI2EN_Pos == RCC_APB1LRSTR_SPI2RST_Pos);
static_assert(RCC_APB1LENR_SPI3EN_Pos == RCC_APB1LRSTR_SPI3RST_Pos);
static_assert(RCC_APB2ENR_SPI1EN_Pos == RCC_APB2RSTR_SPI1RST_Pos);
static_assert(RCC_APB2ENR_SPI4EN_Pos == RCC_APB2RSTR_SPI4RST_Pos);
static_assert(RCC_APB2ENR_SPI5EN_Pos == RCC_APB2RSTR_SPI5RST_Pos);

constexpr DmaLink dma1(uint8_t stream, uint8_t request, IRQn_Type irq)
{
    return {DMA1_Stream0_BASE + 0x18U * stream, DMAMUX1_Channel0_BASE + 4U * stream, stream, request,
            static_cast<int16_t>(irq)};
}

constexpr DmaLink dma2(uint8_t stream, uint8_t request, IRQn_Type irq)
{
    return {DMA2_Stream0_BASE + 0x18U * stream, DMAMUX1_Channel8_BASE + 4U * stream, stream, request,
            static_cast<int16_t>(irq)};
}

static_assert(DMA1_Stream1_BASE == DMA1_Stream0_BASE + 0x18U && DMA1_Stream7_BASE == DMA1_Stream0_BASE + 7U * 0x18U);
static_assert(DMA2_Stream1_BASE == DMA2_Stream0_BASE + 0x18U);

const UnitInfo kUnits[] = {
    {1, SPI1_BASE, Bus::Apb2, RCC_APB2ENR_SPI1EN_Pos, KernelClock::Spi123, SPI1_IRQn, DMA1_BASE, 1,
     dma1(0, 37, DMA1_Stream0_IRQn), dma1(1, 38, DMA1_Stream1_IRQn)},
    {2, SPI2_BASE, Bus::Apb1, RCC_APB1LENR_SPI2EN_Pos, KernelClock::Spi123, SPI2_IRQn, DMA1_BASE, 1,
     dma1(2, 39, DMA1_Stream2_IRQn), dma1(3, 40, DMA1_Stream3_IRQn)},
    {3, SPI3_BASE, Bus::Apb1, RCC_APB1LENR_SPI3EN_Pos, KernelClock::Spi123, SPI3_IRQn, DMA1_BASE, 1,
     dma1(4, 61, DMA1_Stream4_IRQn), dma1(5, 62, DMA1_Stream5_IRQn)},
    {4, SPI4_BASE, Bus::Apb2, RCC_APB2ENR_SPI4EN_Pos, KernelClock::Spi45, SPI4_IRQn, DMA1_BASE, 1,
     dma1(6, 83, DMA1_Stream6_IRQn), dma1(7, 84, DMA1_Stream7_IRQn)},
    {5, SPI5_BASE, Bus::Apb2, RCC_APB2ENR_SPI5EN_Pos, KernelClock::Spi45, SPI5_IRQn, DMA2_BASE, 2,
     dma2(0, 85, DMA2_Stream0_IRQn), dma2(1, 86, DMA2_Stream1_IRQn)},
};

} // namespace

std::span<const UnitInfo> units() noexcept { return kUnits; }

} // namespace stm32_spi
