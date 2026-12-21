// ESP-IDF hooks of the shared CoreLink (multi_controller/D-118).

#include "core_link_platform.hpp"

#include "core/cpu_load.hpp"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/soc.h"

namespace core::platform {

void benchCrash() { esp_system_abort("bench crash command"); }

void prepareRebootToLoader() { REG_SET_BIT(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT); }

std::array<uint8_t, 2> sampleCpuLoad([[maybe_unused]] int64_t now_us)
{
#if CONFIG_CORE_STATUS_CPU_LOAD && CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER && !CONFIG_FREERTOS_SMP && !CONFIG_FREERTOS_UNICORE
    static CpuLoadSampler sampler; // core_cfg task only
    return sampler.sample(static_cast<uint32_t>(now_us),
                          {static_cast<uint32_t>(ulTaskGetIdleRunTimeCounterForCore(0)),
                           static_cast<uint32_t>(ulTaskGetIdleRunTimeCounterForCore(1))});
#else
    return {255, 255};
#endif
}

} // namespace core::platform
