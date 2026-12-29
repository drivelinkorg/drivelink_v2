#pragma once
// What the DMA streams and the timers do on a register access, for the models of
// the H723 and the F411. A model finds the block, checks its clock and
// brings its own rules, which name the sections of its manual.
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "blocks.hpp"
#include "hw_rules.hpp"

namespace stm32_model {

using hw_rules::Rule;

constexpr uint32_t bit(unsigned n) { return 1U << n; }

/// The index of the block that holds `reg`.
template <typename Block, size_t N>
size_t indexOf(const std::array<Block, N> &blocks, const void *reg)
{
    return static_cast<size_t>(static_cast<const char *>(reg) - reinterpret_cast<const char *>(blocks.data())) /
           sizeof(Block);
}

inline std::string unitName(const char *kind, size_t index) { return kind + std::to_string(index + 1U); }

/// Whether the clock is on; a breach of `rule` if not.
bool clocked(uint32_t enable_register, unsigned enable_bit, const Rule &rule, const std::string &name);

/// Plain registers that changed since `seen` with their clock off go back: the chip ignored the write.
template <size_t N, typename Clocked>
void dropUnclocked(const std::array<uint32_t *, N> &words, const std::array<uint32_t, N> &seen, Clocked is_clocked)
{
    bool changed = false;
    for (size_t i = 0; i < N; ++i) { changed = changed || *words[i] != seen[i]; }
    if (!changed || is_clocked()) { return; }
    for (size_t i = 0; i < N; ++i) { *words[i] = seen[i]; }
}

template <size_t N>
void store(const std::array<uint32_t *, N> &words, std::array<uint32_t, N> &seen)
{
    for (size_t i = 0; i < N; ++i) { seen[i] = *words[i]; }
}

/// SPI1 to SPI5, whose enable bits are the same on both chips.
bool spiClocked(size_t index, uint32_t apb1_enable, uint32_t apb2_enable, const Rule &rule);

// -- DMA -------------------------------------------------------------------------

constexpr uint32_t kDmaEn = bit(0);

struct DmaRules {
    const Rule &config;
    const Rule &flags;
};

/// Reads of CR until EN reads 0 after it was cleared.
struct StreamState {
    uint8_t stopping = 0;
};

void readStream(DMA_Stream_TypeDef &stream, StreamState &state, StreamReg which);
/// True if the write turned the stream on. `number` is its number on the controller `dma`.
bool writeStream(DMA_Stream_TypeDef &stream, StreamState &state, StreamReg which, uint32_t value,
                 const DMA_TypeDef &dma, unsigned number, const DmaRules &rules);
void writeDma(DMA_TypeDef &dma, DmaReg which, uint32_t value);

// -- TIM -------------------------------------------------------------------------

struct TimRules {
    const Rule &select;
    const Rule &update;
    const Rule &encoder;
    uint32_t unprescaled_encoders = 0; ///< the timers (bit: number less one) whose encoder mode needs PSC=0
};

struct TimState {
    std::array<uint32_t, 8> plain{}; ///< DIER, CCMR1, CCMR2, RCR and CCR1 to CCR4 as last seen
    uint32_t prescaler = 0;         ///< the active one; PSC is only its preload
    uint32_t reload = 0;            ///< the active one, behind ARR while ARPE=1
    uint32_t ticks = 0;             ///< in the prescaler's counter
    std::array<bool, 2> input{};    ///< TI1 and TI2 after the input filter
};

/// Every timer at reset; TIM2 and TIM5 count to 32 bits on both chips.
void resetTims(std::span<TIM_TypeDef> tims, std::span<TimState> states);
/// A timer's plain registers, which a model looks at before each hooked access: their clock and the CCxS bits.
void lookAtTim(TIM_TypeDef &tim, TimState &state, size_t index, const TimRules &rules, bool (*is_clocked)(size_t));
/// A read of CNT moves a running counter on; the timer ticks that it took, 0 for another register.
uint32_t readTim(TIM_TypeDef &tim, TimState &state, TimReg which);
void writeTim(TIM_TypeDef &tim, TimState &state, TimReg which, uint32_t value, size_t index, const TimRules &rules);

} // namespace stm32_model
