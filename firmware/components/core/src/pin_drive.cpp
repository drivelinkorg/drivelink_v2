#include "core/pin_drive.hpp"

#include "drivelink/hwcaps/drive.hpp"
#include "pin_drive/pin_drive.hpp"

namespace core {
namespace {

namespace hw = drivelink::hwcaps;

const hw::DriveLevelDesc *resolve(const hw::Mcu *mcu, uint8_t pin, defs::PinFunction function, hw::DriveLevel setting,
                                  uint32_t spi_hz)
{
    return mcu == nullptr ? nullptr
                          : hw::resolveDrive(*mcu, pin, static_cast<hw::PinFunction>(function), setting, spi_hz);
}

} // namespace

bool driveAvailable(const hw::Mcu *mcu, uint8_t pin, defs::PinFunction function, uint32_t setting)
{
    const auto level = static_cast<hw::DriveLevel>(setting); // the SET and the saved value are range checked
    return level == hw::DriveLevel::Auto || pin == hw::kNoPin || resolve(mcu, pin, function, level, 0) != nullptr;
}

bool bindPinDrives(InstanceContext &ctx, std::span<DrivenPin> pins, OnChange on_change)
{
    size_t n = 0;
    for (const defs::PinNeed &need : ctx.type().pin_needs) {
        if (need.drive_param_id == defs::kNoParam) {
            continue;
        }
        if (n == pins.size()) {
            return false;
        }
        DrivenPin &pin = pins[n++];
        pin.pin = static_cast<uint8_t>(ctx.param(need.param_id));
        pin.function = need.function;
        if (!ctx.bindParam(need.drive_param_id, &pin.setting, on_change)) {
            return false;
        }
    }
    return n == pins.size();
}

core_os::Err applyPinDrives(const hw::Mcu *mcu, std::span<const DrivenPin> pins, uint32_t spi_hz)
{
    core_os::Err first = core_os::kOk;
    for (const DrivenPin &pin : pins) {
        if (pin.pin == hw::kNoPin) {
            continue;
        }
        const hw::DriveLevelDesc *level = resolve(mcu, pin.pin, pin.function, pin.setting, spi_hz);
        core_os::Err err = core_os::kOk;
        if (level != nullptr) {
            err = pin_drive::set(pin.pin, *level);
        } else if (pin.setting != hw::DriveLevel::Auto) {
            err = -1; // the validation refuses these
        } // else an MCU without drive levels: the driver's own stays
        first = first != core_os::kOk ? first : err;
    }
    return first;
}

} // namespace core
