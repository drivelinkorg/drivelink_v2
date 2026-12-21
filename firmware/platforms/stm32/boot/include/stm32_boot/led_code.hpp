#pragma once

#include <cstdint>
#include <span>

#include "stm32_boot/handoff.hpp"

namespace stm32_boot {

enum class LedCode : uint8_t {
    HealthyHeartbeat = 0,
    LoaderNoValidApp = 1,
    ClockInitFail = 2,
    CrashHardFault = 3,
    CrashMemManage = 4,
    CrashBusFault = 5,
    CrashUsageFault = 6,
    CrashWatchdog = 7,
    CrashOther = 8,
    DfuArming = 9,
    SelfTestPass = 10,
    SelfTestFail = 11,
    SelfTestTimingFail = 12,
    // Loader update engine (M9a): two steady patterns while it rewrites
    // internal flash, two holds.
    UpdateInstalling = 13,    ///< 400 ms on, 100 ms off: copying an image in.
    UpdateRollingBack = 14,   ///< 100 ms on, 400 ms off: restoring the previous image.
    LoaderImageCorrupt = 15,  ///< The installed image fails its check and could not be restored.
    LoaderNoAppNorFail = 16,  ///< No valid app and the external NOR did not answer.
    // Shown by the app, not the loader: the loader that launched it declares
    // an older boot ABI than the app needs (loader_descriptor.hpp).
    LoaderTooOld = 17,
    // Shown by the app during the K1 recovery boot's factory-link trial
    // (M14, multi_controller/D-170): 250 ms on, 250 ms off.
    LinkRecovery = 18,
};

uint8_t blinkCountForCode(LedCode code);
LedCode ledCodeForCrash(CrashReason reason);
bool ledStateAt(LedCode code, uint32_t elapsed_ms);
bool ledGroupStateAt(std::span<const uint8_t> groups, uint32_t elapsed_ms);

}  // namespace stm32_boot
