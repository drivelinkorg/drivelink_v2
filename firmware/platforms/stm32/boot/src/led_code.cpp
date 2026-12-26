#include "stm32_boot/led_code.hpp"

namespace stm32_boot {
namespace {

inline constexpr uint32_t kBlinkOnMs = 150u;
inline constexpr uint32_t kBlinkOffMs = 150u;
inline constexpr uint32_t kBlinkPeriodMs = kBlinkOnMs + kBlinkOffMs;
inline constexpr uint32_t kPauseMs = 1100u;

// The codes shown as one repeating pulse; every other code is a blink count.
struct SteadyPattern {
    LedCode code;
    uint16_t period_ms;
    uint16_t on_ms;
};
constexpr SteadyPattern kSteadyPatterns[] = {
    {LedCode::HealthyHeartbeat, 1000u, 120u}, {LedCode::DfuArming, 100u, 50u},
    {LedCode::UpdateInstalling, 500u, 400u},  {LedCode::UpdateRollingBack, 500u, 100u},
    {LedCode::LinkRecovery, 500u, 250u},
};

}  // namespace

uint8_t blinkCountForCode(LedCode code) {
    switch (code) {
        case LedCode::HealthyHeartbeat:
            return 1u;
        case LedCode::LoaderNoValidApp:
            return 2u;
        case LedCode::ClockInitFail:
            return 3u;
        case LedCode::CrashHardFault:
            return 4u;
        case LedCode::CrashMemManage:
            return 5u;
        case LedCode::CrashBusFault:
            return 6u;
        case LedCode::CrashUsageFault:
            return 7u;
        case LedCode::CrashWatchdog:
            return 8u;
        case LedCode::CrashOther:
            return 9u;
        case LedCode::DfuArming:
            return 0u;
        case LedCode::SelfTestPass:
            return 11u;
        case LedCode::SelfTestFail:
            return 12u;
        case LedCode::SelfTestTimingFail:
            return 13u;
        case LedCode::UpdateInstalling:
        case LedCode::UpdateRollingBack:
        case LedCode::LinkRecovery:
            return 0u;
        case LedCode::LoaderImageCorrupt:
            return 10u;
        case LedCode::LoaderNoAppNorFail:
            return 14u;
        case LedCode::LoaderTooOld:
            return 15u;
    }
    return 9u;
}

LedCode ledCodeForCrash(CrashReason reason) {
    switch (reason) {
        case CrashReason::None:
            return LedCode::HealthyHeartbeat;
        case CrashReason::HardFault:
            return LedCode::CrashHardFault;
        case CrashReason::MemManage:
            return LedCode::CrashMemManage;
        case CrashReason::BusFault:
            return LedCode::CrashBusFault;
        case CrashReason::UsageFault:
            return LedCode::CrashUsageFault;
        case CrashReason::Watchdog:
            return LedCode::CrashWatchdog;
        case CrashReason::ClockInitFail:
            return LedCode::ClockInitFail;
        case CrashReason::Assert:
        case CrashReason::UnexpectedException:
            return LedCode::CrashOther;
    }
    return LedCode::CrashOther;
}

bool ledStateAt(LedCode code, uint32_t elapsed_ms) {
    for (const auto& pattern : kSteadyPatterns) {
        if (code == pattern.code) {
            return (elapsed_ms % pattern.period_ms) < pattern.on_ms;
        }
    }
    const uint32_t count = blinkCountForCode(code);
    const uint32_t burst_ms = count * kBlinkPeriodMs;
    const uint32_t cycle_ms = burst_ms + kPauseMs;
    const uint32_t phase = elapsed_ms % cycle_ms;
    if (phase >= burst_ms) {
        return false;
    }
    return (phase % kBlinkPeriodMs) < kBlinkOnMs;
}

bool ledGroupStateAt(std::span<const uint8_t> groups, uint32_t elapsed_ms) {
    uint32_t cycle = 2u * kPauseMs;
    for (const auto count : groups) {
        cycle += count * kBlinkPeriodMs + kPauseMs;
    }
    uint32_t phase = elapsed_ms % cycle;
    for (const auto count : groups) {
        const uint32_t burst = count * kBlinkPeriodMs;
        if (phase < burst + kPauseMs) {
            return phase < burst && (phase % kBlinkPeriodMs) < kBlinkOnMs;
        }
        phase -= burst + kPauseMs;
    }
    return false;
}

}  // namespace stm32_boot
