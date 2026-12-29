#include "units.hpp"

namespace stm32_model {

using hw_rules::breach;

bool clocked(uint32_t enable_register, unsigned enable_bit, const Rule &rule, const std::string &name)
{
    if ((enable_register & bit(enable_bit)) != 0U) { return true; }
    breach(rule, name + " accessed with its clock off.");
    return false;
}

bool spiClocked(size_t index, uint32_t apb1_enable, uint32_t apb2_enable, const Rule &rule)
{
    constexpr std::array<uint8_t, 5> kBit{12, 14, 15, 13, 20};
    const bool apb1 = index == 1U || index == 2U;
    return clocked(apb1 ? apb1_enable : apb2_enable, kBit[index], rule, unitName("SPI", index));
}

// -- DMA -------------------------------------------------------------------------

void readStream(DMA_Stream_TypeDef &stream, StreamState &state, StreamReg which)
{
    // EN goes to 0 once the current single transfer has ended: one read later here.
    if (which == StreamReg::Cr && state.stopping != 0U && --state.stopping == 0U) { stream.CR.value &= ~kDmaEn; }
}

bool writeStream(DMA_Stream_TypeDef &stream, StreamState &state, StreamReg which, uint32_t value,
                 const DMA_TypeDef &dma, unsigned number, const DmaRules &rules)
{
    const std::string name = "stream " + std::to_string(number);
    const bool on = (stream.CR.value & kDmaEn) != 0U;
    if (on && which != StreamReg::Cr) {
        breach(rules.config, name + ".");
        return false;
    }
    switch (which) {
    case StreamReg::Cr: {
        constexpr uint32_t kFree = 0x1FU; // EN and the interrupt enables
        if (on && ((stream.CR.value ^ value) & ~kFree) != 0U) {
            breach(rules.config, "CR of " + name + ".");
            value = (stream.CR.value & ~kFree) | (value & kFree);
        }
        stream.CR.value = on ? value | kDmaEn : value & ~kDmaEn;
        if (on && (value & kDmaEn) == 0U) { state.stopping = 2; }
        if (on || (value & kDmaEn) == 0U) { return false; }
        constexpr std::array<uint8_t, 4> kFlagShift{0, 6, 16, 22};
        const uint32_t flags = number < 4U ? dma.LISR : dma.HISR;
        if (((flags >> kFlagShift[number % 4U]) & 0x3DU) != 0U) {
            breach(rules.flags, name + ".");
            return false;
        }
        stream.CR.value |= kDmaEn;
        return true;
    }
    case StreamReg::Ndtr: stream.NDTR.value = value & 0xFFFFU; return false;
    case StreamReg::Par: stream.PAR.value = value; return false;
    case StreamReg::M0ar: stream.M0AR.value = value; return false;
    case StreamReg::Fcr: stream.FCR.value = value; return false;
    }
    return false;
}

void writeDma(DMA_TypeDef &dma, DmaReg which, uint32_t value)
{
    if (which == DmaReg::Lifcr) {
        dma.LIFCR.value = value;
        dma.LISR &= ~value;
    } else {
        dma.HIFCR.value = value;
        dma.HISR &= ~value;
    }
}

// -- TIM -------------------------------------------------------------------------

namespace {

constexpr uint32_t kCen = bit(0);
constexpr uint32_t kArpe = bit(7);

bool encoderMode(const TIM_TypeDef &tim) { return (tim.SMCR.value & 7U) >= 1U && (tim.SMCR.value & 7U) <= 3U; }

void writeTimCr1(TIM_TypeDef &tim, TimState &state, uint32_t value, const std::string &name, const TimRules &rules)
{
    if ((value & kArpe) == 0U) { state.reload = tim.ARR.value; }
    if ((tim.CR1.value & kCen) == 0U && (value & kCen) != 0U) {
        if (state.prescaler != tim.PSC.value) { breach(rules.update, name + " starts with an old prescaler."); }
        if (state.reload != tim.ARR.value) { breach(rules.update, name + " starts with an old period."); }
        if (encoderMode(tim) && tim.PSC.value != 0U) { breach(rules.encoder, name + " has a prescaler."); }
    }
    tim.CR1.value = value;
}

} // namespace

void resetTims(std::span<TIM_TypeDef> tims, std::span<TimState> states)
{
    for (size_t i = 0; i < tims.size(); ++i) {
        tims[i] = TIM_TypeDef{};
        states[i] = TimState{};
        tims[i].ARR.value = i == 1U || i == 4U ? 0xFFFF'FFFFU : 0xFFFFU;
        states[i].reload = tims[i].ARR.value;
    }
}

void checkCaptureSelect(TIM_TypeDef &tim, TimState &state, size_t index, const TimRules &rules)
{
    const std::array<uint32_t *, 2> ccmr{&tim.CCMR1, &tim.CCMR2};
    for (unsigned channel = 0; channel < 4U; ++channel) {
        uint32_t &now = *ccmr[channel / 2U];
        const uint32_t before = state.ccmr[channel / 2U];
        const uint32_t select = 3U << (8U * (channel % 2U)); // CCxS, at the start of the channel's half
        if (((now ^ before) & select) != 0U && (tim.CCER.value & bit(4U * channel)) != 0U) {
            breach(rules.select, unitName("TIM", index) + " CC" + std::to_string(channel + 1U) + "S.");
            now = (now & ~select) | (before & select);
        }
    }
    state.ccmr = {tim.CCMR1, tim.CCMR2};
}

uint32_t readTim(TIM_TypeDef &tim, const TimState &state, TimReg which)
{
    if (which != TimReg::Cnt) { return 0; }
    constexpr uint32_t kReadTicks = 8; // a loop around the read takes a few
    if ((tim.CR1.value & kCen) != 0U && (tim.SMCR.value & 7U) == 0U) {
        const uint64_t period = uint64_t{state.reload} + 1U;
        const uint32_t counts = kReadTicks / (state.prescaler + 1U);
        tim.CNT.value = static_cast<uint32_t>((uint64_t{tim.CNT.value} + counts) % period);
    }
    return kReadTicks;
}

void writeTim(TIM_TypeDef &tim, TimState &state, TimReg which, uint32_t value, size_t index, const TimRules &rules)
{
    const std::string name = unitName("TIM", index);
    switch (which) {
    case TimReg::Cr1: writeTimCr1(tim, state, value, name, rules); return;
    case TimReg::Cr2: tim.CR2.value = value; return;
    case TimReg::Smcr: tim.SMCR.value = value; return;
    case TimReg::Sr: tim.SR.value &= value; return; // a flag clears with a 0
    case TimReg::Egr:
        if ((value & bit(0)) != 0U) { // UG
            state.prescaler = tim.PSC.value;
            state.reload = tim.ARR.value;
            tim.CNT.value = 0;
            tim.SR.value |= bit(0); // UIF
        }
        return;
    case TimReg::Ccer: tim.CCER.value = value; return;
    case TimReg::Cnt: tim.CNT.value = value; return;
    case TimReg::Psc: tim.PSC.value = value & 0xFFFFU; return;
    case TimReg::Arr:
        if ((tim.CR1.value & kCen) != 0U && encoderMode(tim)) {
            breach(rules.encoder, name + " ARR written while it counts.");
        }
        tim.ARR.value = value;
        if ((tim.CR1.value & kArpe) == 0U) { state.reload = value; }
        return;
    case TimReg::Bdtr: tim.BDTR.value = value; return;
    }
}

} // namespace stm32_model
