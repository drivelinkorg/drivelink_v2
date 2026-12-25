#include "stm32_module_adapters/adapters.hpp"

#include <atomic>

namespace stm32_module_adapters {
namespace {
namespace hc = drivelink::hwcaps;
std::atomic<const hc::Mcu *> g_mcu{nullptr};

/// The mapping that gives `pin_code` the function `fn` on `peripheral` unit
/// `unit`; null without one, or when its number is not an alternate function.
const hc::PinAltFunc *altFunction(uint8_t pin_code, hc::PinFunction fn, hc::PeripheralKind peripheral,
                                  uint8_t unit) noexcept
{
    const hc::Mcu *mcu = g_mcu.load(std::memory_order_acquire);
    if (mcu == nullptr || unit == hc::kNoUnit) { return nullptr; }
    const hc::PinDesc *pin = hc::findPin(*mcu, pin_code);
    if (pin == nullptr) { return nullptr; }
    const hc::PinAltFunc *alt = hc::findAltFunc(*pin, fn, unit, peripheral);
    return alt != nullptr && alt->alt_func <= 15U ? alt : nullptr;
}
} // namespace

void setMcu(const hc::Mcu &mcu) noexcept { g_mcu.store(&mcu, std::memory_order_release); }

bool findTimerPin(uint8_t pin_code, hc::PinFunction fn, uint8_t unit, TimerPin &out) noexcept
{
    const hc::PinAltFunc *alt = altFunction(pin_code, fn, hc::PeripheralKind::Timer, unit);
    if (alt == nullptr || alt->channel < 1U || alt->channel > 4U) { return false; }
    out = TimerPin{alt->channel, alt->alt_func};
    return true;
}

bool isMcuPin(uint8_t pin_code) noexcept
{
    const hc::Mcu *mcu = g_mcu.load(std::memory_order_acquire);
    return mcu != nullptr && hc::findPin(*mcu, pin_code) != nullptr;
}

bool findAltFunctions(hc::PeripheralKind peripheral, uint8_t unit, std::span<AltPin> pins) noexcept
{
    for (AltPin &pin : pins) {
        const hc::PinAltFunc *alt = altFunction(pin.code, pin.fn, peripheral, unit);
        if (alt == nullptr) { return false; }
        pin.af = alt->alt_func;
    }
    return true;
}

} // namespace stm32_module_adapters
