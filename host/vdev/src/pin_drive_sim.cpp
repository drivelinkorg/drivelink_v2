// drivelink-vdev's pins (pin_drive/pin_drive.hpp). It records the level of each pin and prints
// a line when one leaves the pin's default or changes later, so a run with `auto` settings
// prints nothing. Tests read the line.
#include "pin_drive_sim.hpp"

#include <array>
#include <atomic>
#include <cstdio>
#include <iostream>

#include "drivelink/hwcaps/drive.hpp"
#include "pin_drive/pin_drive.hpp"

namespace {

using drivelink::hwcaps::DriveLevel;
using drivelink::hwcaps::PinFunction;

std::atomic<const drivelink::hwcaps::Mcu *> g_mcu{nullptr};
std::array<std::atomic<DriveLevel>, 256> g_levels{}; // Auto: never set

const char *name(DriveLevel level)
{
    constexpr std::array<const char *, 5> kNames{"auto", "low", "medium", "high", "very_high"};
    const auto index = static_cast<size_t>(level);
    return index < kNames.size() ? kNames[index] : "?";
}

/// `auto` on an ordinary output or on a reset line, which starts lower on some chips.
bool isDefault(uint8_t pin, DriveLevel level)
{
    const drivelink::hwcaps::Mcu *mcu = g_mcu.load();
    for (const PinFunction fn : {PinFunction::GpioOut, PinFunction::GpioOpenDrain}) {
        const auto *desc =
            mcu == nullptr ? nullptr : drivelink::hwcaps::resolveDrive(*mcu, pin, fn, DriveLevel::Auto, 0);
        if (desc != nullptr && desc->level == level) {
            return true;
        }
    }
    return false;
}

} // namespace

void drivelink::vdev::resetPinDrive(const drivelink::hwcaps::Mcu &mcu)
{
    g_mcu.store(&mcu);
    for (auto &level : g_levels) {
        level.store(DriveLevel::Auto);
    }
}

core_os::Err pin_drive::set(uint8_t pin, const drivelink::hwcaps::DriveLevelDesc &level)
{
    const DriveLevel last = g_levels[pin].exchange(level.level);
    if (last == DriveLevel::Auto ? !isDefault(pin, level.level) : last != level.level) {
        // One write from a fixed buffer: a loop's tick may be the caller.
        std::array<char, 48> line{};
        std::snprintf(line.data(), line.size(), "vdev: pin %u drive %s\n", pin, name(level.level));
        std::cerr << line.data(); // stdio buffers stderr on a Windows pipe
    }
    return core_os::kOk;
}
