#include "stm32_tim/tim_math.hpp"

#include <array>
#include <cmath>

namespace stm32_tim {
namespace {

constexpr uint64_t kNsPerS = 1'000'000'000ULL;
constexpr uint64_t kMaxPrescale = 65536ULL; // PSC is 16 bits on every STM32 timer

/// Filter length in sampling-clock counts of ICxF (RM0468, TIMx_CCMR1 IC1F):
/// 1..3 sample at fCK_INT, 4..15 at fDTS / divider.
struct FilterStep {
    uint8_t divider; ///< of fDTS; 0 = sampled at fCK_INT
    uint8_t samples; ///< N
};
constexpr std::array<FilterStep, 16> kFilterSteps{{
    {0, 0},  {0, 2},  {0, 4},  {0, 8},  {2, 6},  {2, 8},  {4, 6},  {4, 8},
    {8, 6},  {8, 8},  {16, 5}, {16, 6}, {16, 8}, {32, 5}, {32, 6}, {32, 8},
}};

/// The longest pulse, in timer clock counts, that a filter always rejects. A
/// transition passes after N equal samples in a row (RM0468, TIMx_CCMR1
/// ICxF), and a pulse just over N - 1 sample periods can still land on N
/// samples, so only pulses shorter than (N - 1) periods are always rejected.
constexpr uint32_t rejectCounts(uint8_t ckd, uint8_t icf) noexcept
{
    const FilterStep step = kFilterSteps[icf];
    const uint32_t periods = step.samples - 1U;
    if (step.divider == 0) { return periods; }
    return periods * step.divider * (1U << ckd);
}
static_assert(rejectCounts(2, 15) == kMaxFilterCounts);

uint32_t countsToNs(uint32_t counts, uint32_t clock_hz) noexcept
{
    return static_cast<uint32_t>(static_cast<uint64_t>(counts) * kNsPerS / clock_hz);
}

} // namespace

std::optional<TimeBase> timeBaseFor(uint32_t clock_hz, uint32_t freq_hz, uint32_t max_reload) noexcept
{
    if (clock_hz == 0 || freq_hz == 0 || freq_hz > clock_hz / 2U || max_reload == 0) { return std::nullopt; }
    const uint64_t max_period = static_cast<uint64_t>(max_reload) + 1U;
    // The smallest prescale whose exact period fits; rounding may push it one
    // count over, then the next prescale does.
    uint64_t prescale = (clock_hz + freq_hz * max_period - 1U) / (freq_hz * max_period);
    if (prescale == 0) { prescale = 1; }
    for (; prescale <= kMaxPrescale; ++prescale) {
        const uint64_t step = prescale * freq_hz;
        const uint64_t period = (clock_hz + step / 2U) / step;
        if (period > max_period) { continue; }
        if (period < 2U) { return std::nullopt; }
        return TimeBase{static_cast<uint32_t>(prescale - 1U), static_cast<uint32_t>(period - 1U)};
    }
    return std::nullopt;
}

uint32_t dutyToCompare(float duty, uint32_t period) noexcept
{
    if (!std::isfinite(duty)) { return 0; }
    double magnitude = std::fabs(static_cast<double>(duty));
    if (magnitude > 1.0) { magnitude = 1.0; }
    // NOLINTNEXTLINE(bugprone-incorrect-roundings): never negative, and std::lround would change the timer code
    const auto compare = static_cast<uint32_t>(magnitude * period + 0.5);
    return compare > period ? period : compare;
}

uint32_t scaleTicks(uint32_t ticks, uint32_t bits, uint32_t period) noexcept
{
    if (bits == 0 || bits > 31) { return 0; }
    const uint64_t scaled =
        (static_cast<uint64_t>(ticks) * period + (1ULL << (bits - 1U))) >> bits;
    return scaled > period ? period : static_cast<uint32_t>(scaled);
}

InputFilter inputFilterFor(uint32_t clock_hz, uint32_t glitch_ns) noexcept
{
    if (glitch_ns == 0 || clock_hz == 0) { return {}; }
    // A filter of c counts always rejects pulses shorter than c / clock_hz seconds.
    const uint64_t needed = static_cast<uint64_t>(glitch_ns) * clock_hz;
    InputFilter best{};
    uint32_t best_counts = 0;
    for (uint8_t ckd = 0; ckd <= 2; ++ckd) {
        for (uint8_t icf = 1; icf < uint8_t{kFilterSteps.size()}; ++icf) {
            const uint32_t counts = rejectCounts(ckd, icf);
            if (static_cast<uint64_t>(counts) * kNsPerS < needed) { continue; }
            if (best_counts == 0 || counts < best_counts) {
                best_counts = counts;
                best = InputFilter{ckd, icf, countsToNs(counts, clock_hz), false};
            }
        }
    }
    if (best_counts != 0) { return best; }
    return InputFilter{2, 15, countsToNs(kMaxFilterCounts, clock_hz), true};
}

} // namespace stm32_tim
