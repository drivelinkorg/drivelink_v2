#include "stm32_module_adapters/adapters.hpp"

#include <atomic>

namespace stm32_module_adapters {
namespace {
namespace hc = drivelink::hwcaps;
std::atomic<const hc::Mcu *> g_mcu{nullptr};
} // namespace

void setMcu(const hc::Mcu &mcu) noexcept { g_mcu.store(&mcu, std::memory_order_release); }

bool findTimerPin(uint8_t pin_code, hc::PinFunction fn, uint8_t unit, TimerPin &out) noexcept
{
    const hc::Mcu *mcu = g_mcu.load(std::memory_order_acquire);
    if (mcu == nullptr || unit == hc::kNoUnit) { return false; }
    const hc::PinDesc *pin = hc::findPin(*mcu, pin_code);
    if (pin == nullptr) { return false; }
    const hc::PinAltFunc *alt = hc::findAltFunc(*pin, fn, unit, hc::PeripheralKind::Timer);
    if (alt == nullptr || alt->channel < 1U || alt->channel > 4U || alt->alt_func > 15U) { return false; }
    out = TimerPin{alt->channel, alt->alt_func};
    return true;
}

bool isMcuPin(uint8_t pin_code) noexcept
{
    const hc::Mcu *mcu = g_mcu.load(std::memory_order_acquire);
    return mcu != nullptr && hc::findPin(*mcu, pin_code) != nullptr;
}

bool findAltFunction(uint8_t pin_code, hc::PinFunction fn, hc::PeripheralKind peripheral, uint8_t unit,
                     uint8_t &af) noexcept
{
    const hc::Mcu *mcu = g_mcu.load(std::memory_order_acquire);
    if (mcu == nullptr || unit == hc::kNoUnit) { return false; }
    const hc::PinDesc *pin = hc::findPin(*mcu, pin_code);
    if (pin == nullptr) { return false; }
    const hc::PinAltFunc *alt = hc::findAltFunc(*pin, fn, unit, peripheral);
    if (alt == nullptr || alt->alt_func > 15U) { return false; }
    af = alt->alt_func;
    return true;
}

} // namespace stm32_module_adapters
