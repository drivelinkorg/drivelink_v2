#pragma once

#include "stm32_iwdg/iwdg_math.hpp"

/// The independent watchdog of the target's family (IWDG1 on the H7, IWDG on
/// the F4, from `src/family/<family>/iwdg_family.hpp`). Once started it can't
/// be stopped until reset.
namespace stm32_iwdg {

/// Start the IWDG with `setting` and load its counter. False if the
/// prescaler and reload never reached the IWDG's clock domain (bounded wait).
bool start(IwdgSetting setting) noexcept;

/// Reload the counter. Safe from any context.
void feed() noexcept;

} // namespace stm32_iwdg
