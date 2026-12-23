#include "fake_pin_drive.hpp"

#include "pin_drive/pin_drive.hpp"

namespace fake_pin_drive {

std::array<std::atomic<drivelink::hwcaps::DriveLevel>, 256> levels{};
std::atomic<unsigned> sets{0};
std::atomic<core_os::Err> error{core_os::kOk};

void reset()
{
    for (auto &level : levels) { level = drivelink::hwcaps::DriveLevel::Auto; }
    sets = 0;
    error = core_os::kOk;
}

} // namespace fake_pin_drive

namespace pin_drive {

core_os::Err set(uint8_t pin, const drivelink::hwcaps::DriveLevelDesc &level)
{
    ++fake_pin_drive::sets;
    const core_os::Err err = fake_pin_drive::error;
    if (err == core_os::kOk) { fake_pin_drive::levels[pin] = level.level; }
    return err;
}

} // namespace pin_drive
