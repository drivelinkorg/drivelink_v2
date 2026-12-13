// crash_report.hpp is pure so the native tests can build it; this checks its
// RCC_RSR bits and fault-status bits against the device header (RM0468).

#include "stm32_core_os/crash_report.hpp"
#include "stm32h7xx.h"

namespace stm32_core_os {

static_assert(rsr::kBor == RCC_RSR_BORRSTF);
static_assert(rsr::kPin == RCC_RSR_PINRSTF);
static_assert(rsr::kPor == RCC_RSR_PORRSTF);
static_assert(rsr::kSoftware == RCC_RSR_SFTRSTF);
static_assert(rsr::kIwdg1 == RCC_RSR_IWDG1RSTF);
static_assert(rsr::kWwdg1 == RCC_RSR_WWDG1RSTF);
static_assert(kCfsrMmarValid == SCB_CFSR_MMARVALID_Msk);
static_assert(kCfsrBfarValid == SCB_CFSR_BFARVALID_Msk);

} // namespace stm32_core_os
