// STM32 IWDG start and feed (see stm32_iwdg/iwdg.hpp) over ST's LL, which is
// the same on the H7 and the F4; the instance is the family's.
#include "stm32_iwdg/iwdg.hpp"

#include "iwdg_family.hpp"
#include "stm32_device.h"

namespace stm32_iwdg {

static_assert(LL_IWDG_PRESCALER_4 == 0U && LL_IWDG_PRESCALER_256 == kMaxPrescaler);
static_assert(IWDG_RLR_RL == kMaxReload);

namespace {

bool waitReady(IWDG_TypeDef* iwdg) noexcept
{
    for (uint32_t i = 0U; i < 1'000'000U; ++i) {
        if (LL_IWDG_IsReady(iwdg) != 0U) {
            return true;
        }
    }
    return false;
}

} // namespace

bool start(IwdgSetting setting) noexcept
{
    IWDG_TypeDef* const iwdg = family::instance();
    LL_IWDG_Enable(iwdg);
    // Drain any pending update a bootloader wrote before LSI ran (STM32F4 ROM
    // DFU writes PR=/256 with LSI off, leaving PVU=1 across Go; a PR or RLR
    // write while PVU/RVU is set is ignored — AN2606 / RM0383 / RM0468).
    if (!waitReady(iwdg)) {
        return false;
    }
    LL_IWDG_EnableWriteAccess(iwdg);
    LL_IWDG_SetPrescaler(iwdg, setting.prescaler);
    LL_IWDG_SetReloadCounter(iwdg, setting.reload);
    if (!waitReady(iwdg)) {
        return false;
    }
    LL_IWDG_ReloadCounter(iwdg);
    return true;
}

void feed() noexcept { LL_IWDG_ReloadCounter(family::instance()); }

} // namespace stm32_iwdg
