#pragma once

#include <cstdint>
#include <optional>

/// Pure arithmetic of the STM32 TIM driver: no registers, tested natively.
namespace stm32_tim {

/// A counter's time base: PSC and ARR. The counter runs at
/// clock / (prescaler + 1) and wraps every `reload + 1` counts.
struct TimeBase {
    uint32_t prescaler = 0; ///< PSC, 0..65535
    uint32_t reload = 0;    ///< ARR, 1..max_reload
    constexpr uint32_t period() const noexcept { return reload + 1U; }
    bool operator==(const TimeBase &) const = default;
};

/// The time base for `freq_hz` from a `clock_hz` timer clock: the smallest
/// prescaler whose period fits `max_reload` (0xFFFF or 0xFFFFFFFF), which
/// gives the finest duty steps, and the period rounded to whole counts.
/// nullopt when the frequency is 0, above clock / 2, or too low for a 16-bit
/// prescaler.
std::optional<TimeBase> timeBaseFor(uint32_t clock_hz, uint32_t freq_hz, uint32_t max_reload) noexcept;

/// The PWM mode 1 compare value for a duty magnitude: |duty| clamped to
/// [0, 1], rounded to whole counts of `period`. A non-finite duty gives 0.
/// `period` itself is 100 % (CCR > ARR keeps the output active).
uint32_t dutyToCompare(float duty, uint32_t period) noexcept;

/// `ticks` out of `2^bits` scaled to counts of `period`, rounded; at most
/// `period`. Used for the servo's duty ticks.
uint32_t scaleTicks(uint32_t ticks, uint32_t bits, uint32_t period) noexcept;

/// The input filter for an encoder (D-156): CR1.CKD and ICxF.
struct InputFilter {
    uint8_t ckd = 0;          ///< CR1.CKD: tDTS = tCK_INT << ckd (0..2)
    uint8_t icf = 0;          ///< CCMR ICxF: 0 = no filter
    uint32_t applied_ns = 0;  ///< the shortest pulse it lets through, rounded down
    bool capped = false;      ///< the request was longer than the longest filter
    bool operator==(const InputFilter &) const = default;
};

/// The shortest filter (RM0468 ICxF table, CKD 0..2) that rejects pulses of at
/// least `glitch_ns`, or the longest one, `capped`, when none does. 0 turns
/// the filter off.
InputFilter inputFilterFor(uint32_t clock_hz, uint32_t glitch_ns) noexcept;

/// The longest input filter in timer clock counts (fDTS/32, N = 8, CKD /4).
inline constexpr uint32_t kMaxFilterCounts = 32U * 8U * 4U;

/// Extends a 16-bit encoder count to int32 (D-157): each update adds the
/// signed 16-bit difference from the previous raw count. Correct while fewer
/// than 32,768 counts pass between updates. Not thread-safe: one reader.
class CountExtender {
public:
    /// Start from `raw` with a total of 0.
    void reset(uint16_t raw) noexcept
    {
        m_last = raw;
        m_total = 0;
    }
    /// The total after the counter moved to `raw`. Wraps like int32.
    int32_t update(uint16_t raw) noexcept
    {
        const auto delta = static_cast<int16_t>(static_cast<uint16_t>(raw - m_last));
        m_last = raw;
        m_total = static_cast<int32_t>(static_cast<uint32_t>(m_total) + static_cast<uint32_t>(static_cast<int32_t>(delta)));
        return m_total;
    }
    int32_t total() const noexcept { return m_total; }

private:
    uint16_t m_last = 0;
    int32_t m_total = 0;
};

} // namespace stm32_tim
