#include "stm32_cm7/rom_jump.hpp"

#include "stm32_cm/vector_jump.hpp"
#include "stm32_cm7/mpu_cache.hpp"
#include "stm32h7xx.h"

namespace stm32_cm7 {

[[noreturn]] void jumpToVectorTable(uint32_t vector_base) {
    stm32_cm::quietCore();

    if ((SCB->CCR & SCB_CCR_DC_Msk) != 0u) {
        SCB_CleanInvalidateDCache();
        SCB_DisableDCache();
    }
    if ((SCB->CCR & SCB_CCR_IC_Msk) != 0u) {
        SCB_DisableICache();
    }
    disableAllMpuRegions();

    stm32_cm::branchToVectorTable(vector_base);
}

}  // namespace stm32_cm7
