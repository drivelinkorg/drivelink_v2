// STM32 IWDG start and feed (see stm32_iwdg/iwdg.hpp) over ST's LL, which is
// the same on the H7 and the F4; the instance is the family's.
#include "stm32_iwdg/iwdg.hpp"

#include "iwdg_family.hpp"
#include "stm32_device.h"

namespace stm32_iwdg {

static_assert(LL_IWDG_PRESCALER_4 == 0U && LL_IWDG_PRESCALER_256 == kMaxPrescaler);
static_assert(IWDG_RLR_RL == kMaxReload);

bool start(IwdgSetting setting) noexcept
{
    IWDG_TypeDef *const iwdg = family::instance();
    LL_IWDG_Enable(iwdg);
    LL_IWDG_EnableWriteAccess(iwdg);
    LL_IWDG_SetPrescaler(iwdg, setting.prescaler);
    LL_IWDG_SetReloadCounter(iwdg, setting.reload);
    for (uint32_t i = 0U; i < 1'000'000U; ++i) {
        if (LL_IWDG_IsReady(iwdg) != 0U) {
            LL_IWDG_ReloadCounter(iwdg);
            return true;
        }
    }
    return false;
}

void feed() noexcept { LL_IWDG_ReloadCounter(family::instance()); }

} // namespace stm32_iwdg
