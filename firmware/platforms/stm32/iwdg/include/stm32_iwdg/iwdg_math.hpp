#pragma once

#include <cstdint>
#include <optional>

/// Pure IWDG timing (no CMSIS): the prescaler and reload for a timeout. The
/// IWDG counts the LSI divided by 4 << PR (PR 0..6, /4../256) down from the
/// 12-bit reload, so it resets after (reload + 1) * (4 << PR) LSI periods
/// (RM0468 IWDG, RM0383 IWDG). The LSI is an RC oscillator with a wide
/// tolerance, so the setting is computed at the fastest LSI the datasheet
/// allows: the real timeout is never shorter than asked.
namespace stm32_iwdg {

struct IwdgSetting {
    uint8_t prescaler = 0; ///< PR value: divider 4 << prescaler
    uint16_t reload = 0;   ///< RLR value, 0..0xFFF
};

inline constexpr uint8_t kMaxPrescaler = 6;
inline constexpr uint32_t kMaxReload = 0xFFF;

/// The smallest prescaler whose reload holds `timeout_ms` at `lsi_max_hz`,
/// or nothing when the timeout is zero or longer than the IWDG can count.
constexpr std::optional<IwdgSetting> settingFor(uint32_t timeout_ms, uint32_t lsi_max_hz) noexcept
{
    if (timeout_ms == 0 || lsi_max_hz == 0) { return std::nullopt; }
    for (uint8_t prescaler = 0; prescaler <= kMaxPrescaler; ++prescaler) {
        const uint64_t divider_ms = uint64_t{4U << prescaler} * 1000U;
        const uint64_t counts = (uint64_t{timeout_ms} * lsi_max_hz + divider_ms - 1U) / divider_ms;
        if (counts <= kMaxReload + 1U) {
            return IwdgSetting{prescaler, static_cast<uint16_t>(counts - 1U)};
        }
    }
    return std::nullopt;
}

/// The timeout of `setting` in microseconds with the LSI at `lsi_hz`.
constexpr uint64_t timeoutUs(IwdgSetting setting, uint32_t lsi_hz) noexcept
{
    if (lsi_hz == 0) { return 0; }
    return (uint64_t{setting.reload} + 1U) * (uint64_t{4U} << setting.prescaler) * 1'000'000U / lsi_hz;
}

} // namespace stm32_iwdg
