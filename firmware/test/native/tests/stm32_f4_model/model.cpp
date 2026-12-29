// What the STM32F411's SPI, DMA and timers do on a register access, and the
// rules that a driver has to keep (rules.hpp). The bits are RM0383's.
#include "stm32_device.h"

#include "../stm32_model/units.hpp"
#include "rules.hpp"

namespace f4_model {

Chip chip;

namespace {

using hw_rules::breach;
using namespace stm32_model;

constexpr DmaRules kDmaRules{rules::kDmaConfig, rules::kDmaFlags};
constexpr TimRules kTimRules{rules::kTimSelect, rules::kTimUpdate, rules::kTimEncoder};

/// What the registers don't show.
struct Hidden {
    std::array<std::array<StreamState, 8>, 2> stream{};
    std::array<TimState, 11> tim{};
};
Hidden hidden;

bool spiClocked(size_t i)
{
    constexpr std::array<uint8_t, 5> kBit{12, 14, 15, 13, 20};
    const bool apb1 = i == 1U || i == 2U;
    return clocked(apb1 ? f4_shim::rcc.APB1ENR : f4_shim::rcc.APB2ENR, kBit[i], rules::kClock, unitName("SPI", i));
}

bool dmaClocked(size_t controller)
{
    return clocked(f4_shim::rcc.AHB1ENR, 21U + static_cast<unsigned>(controller), rules::kClock,
                   unitName("DMA", controller));
}

bool timClocked(size_t i)
{
    // TIM1 to TIM5 and TIM9 to TIM11; the F411 has no TIM6 to TIM8.
    constexpr std::array<uint8_t, 11> kBit{0, 0, 1, 2, 3, 0, 0, 0, 16, 17, 18};
    const bool apb2 = i == 0U || i >= 8U;
    return clocked(apb2 ? f4_shim::rcc.APB2ENR : f4_shim::rcc.APB1ENR, kBit[i], rules::kClock, unitName("TIM", i));
}

/// Whether a stream that moves this SPI's data register is on.
bool streamsRun(const SPI_TypeDef &spi)
{
    const auto dr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&spi.DR));
    for (const DmaBlock &dma : chip.dma) {
        for (const DMA_Stream_TypeDef &stream : dma.streams) {
            if (stream.PAR.value == dr && (stream.CR.value & kDmaEn) != 0U) { return true; }
        }
    }
    return false;
}

struct StreamRef {
    size_t controller;
    size_t number;
};

StreamRef streamOf(const void *reg)
{
    const size_t controller = indexOf(chip.dma, reg);
    return {controller, indexOf(chip.dma[controller].streams, reg)};
}

} // namespace

void sync()
{
    for (size_t i = 0; i < chip.tim.size(); ++i) { checkCaptureSelect(chip.tim[i], hidden.tim[i], i, kTimRules); }
}

Session::Session()
{
    hw_rules::expectNone(); // of an earlier fixture in the same case
    chip = Chip{};
    hidden = Hidden{};
    for (size_t i = 0; i < chip.tim.size(); ++i) { resetTim(chip.tim[i], hidden.tim[i], i == 1U || i == 4U); }
}

Session::~Session()
{
    sync();
    hw_rules::expectNone();
}

void onRead(const void *reg, SpiReg) { (void)spiClocked(indexOf(chip.spi, reg)); }

void onWrite(void *reg, SpiReg which, uint32_t value)
{
    const size_t i = indexOf(chip.spi, reg);
    SPI_TypeDef &spi = chip.spi[i];
    if (!spiClocked(i)) { return; }
    if (which == SpiReg::Cr2) {
        spi.CR2.value = value;
        return;
    }
    constexpr uint32_t kSpe = bit(6);
    constexpr uint32_t kConfig = bit(13) | bit(11) | bit(1) | bit(0); // CRCEN, DFF, CPOL, CPHA
    if ((spi.CR1.value & kSpe) != 0U) {
        // RM0383 asks for SPE=0 without saying what a write does otherwise, so it goes in. A write
        // that clears SPE may clear the rest too.
        if ((value & kSpe) != 0U && ((spi.CR1.value ^ value) & kConfig) != 0U) {
            breach(rules::kSpiConfig, unitName("SPI", i) + ".");
        }
        if ((value & kSpe) == 0U && streamsRun(spi)) {
            breach(rules::kSpiDmaClose, unitName("SPI", i) + " SPE off with a stream on.");
        }
    }
    spi.CR1.value = value;
}

} // namespace f4_model

void stm32_model::onRead(const void *reg, StreamReg which)
{
    const auto [controller, number] = f4_model::streamOf(reg);
    if (!f4_model::dmaClocked(controller)) { return; }
    readStream(f4_model::chip.dma[controller].streams[number], f4_model::hidden.stream[controller][number], which);
}

void stm32_model::onWrite(void *reg, StreamReg which, uint32_t value)
{
    const auto [controller, number] = f4_model::streamOf(reg);
    if (!f4_model::dmaClocked(controller)) { return; }
    f4_model::DmaBlock &dma = f4_model::chip.dma[controller];
    (void)writeStream(dma.streams[number], f4_model::hidden.stream[controller][number], which, value, dma.regs,
                      static_cast<unsigned>(number), f4_model::kDmaRules);
}

void stm32_model::onRead(const void *, DmaReg) {}

void stm32_model::onWrite(void *reg, DmaReg which, uint32_t value)
{
    const size_t i = indexOf(f4_model::chip.dma, reg);
    if (f4_model::dmaClocked(i)) { writeDma(f4_model::chip.dma[i].regs, which, value); }
}

void stm32_model::onRead(const void *reg, TimReg which)
{
    const size_t i = indexOf(f4_model::chip.tim, reg);
    if (!f4_model::timClocked(i)) { return; }
    f4_model::sync();
    (void)readTim(f4_model::chip.tim[i], f4_model::hidden.tim[i], which);
}

void stm32_model::onWrite(void *reg, TimReg which, uint32_t value)
{
    const size_t i = indexOf(f4_model::chip.tim, reg);
    if (!f4_model::timClocked(i)) { return; }
    f4_model::sync();
    writeTim(f4_model::chip.tim[i], f4_model::hidden.tim[i], which, value, i, f4_model::kTimRules);
}
