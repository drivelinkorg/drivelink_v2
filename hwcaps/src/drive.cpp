#include "drivelink/hwcaps/drive.hpp"

#include <algorithm>

#include "find_first.hpp"

namespace drivelink::hwcaps {

namespace {

const DrivePin *findDrivePin(const Mcu &mcu, uint8_t pin) noexcept
{
    return findFirst(mcu.drive.pins, &DrivePin::code, pin);
}

/// The level `pin` runs at when nothing sets it.
DriveLevel defaultLevel(const Mcu &mcu, uint8_t pin, PinFunction fn) noexcept
{
    if (fn == PinFunction::GpioOpenDrain && mcu.drive.open_drain_level != DriveLevel::Auto) {
        return mcu.drive.open_drain_level;
    }
    const DrivePin *own = findDrivePin(mcu, pin);
    return own != nullptr ? own->default_level : mcu.drive.default_level;
}

} // namespace

const DriveLevelDesc *findDriveLevel(const Mcu &mcu, DriveLevel level) noexcept
{
    return findFirst(mcu.drive.levels, &DriveLevelDesc::level, level);
}

DriveLevel driveLimit(const Mcu &mcu, uint8_t pin) noexcept
{
    if (mcu.drive.levels.empty() || findPin(mcu, pin) == nullptr) {
        return DriveLevel::Auto;
    }
    const DrivePin *own = findDrivePin(mcu, pin);
    return own != nullptr ? own->max_level : mcu.drive.levels.back().level;
}

const DriveLevelDesc *resolveDrive(const Mcu &mcu, uint8_t pin, PinFunction fn, DriveLevel setting,
                                   uint32_t spi_hz) noexcept
{
    const DriveLevel limit = driveLimit(mcu, pin);
    if (setting != DriveLevel::Auto) {
        return setting <= limit ? findDriveLevel(mcu, setting) : nullptr;
    }
    const DriveLevel start = std::min(defaultLevel(mcu, pin, fn), limit);
    const uint32_t clock_hz = defaultPeripheralFor(mcu, fn) == PeripheralKind::Spi ? spi_hz : 0U;
    const DriveLevelDesc *chosen = nullptr;
    for (const DriveLevelDesc &entry : mcu.drive.levels) {
        if (entry.level < start) {
            continue;
        }
        if (entry.level > limit) {
            break;
        }
        chosen = &entry;
        // Half the rating, in Hz. A chip without ratings stays at the default.
        if (entry.rated_mhz == 0U || clock_hz <= entry.rated_mhz * 500'000U) {
            break;
        }
    }
    return chosen;
}

} // namespace drivelink::hwcaps
