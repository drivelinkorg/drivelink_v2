#include "drivelink/update/error.hpp"

#include <algorithm>
#include <array>

namespace drivelink::update {
namespace {
constexpr std::array names{"envelope", "newer",    "no_key",  "unknown_key", "old_key",
                                      "signature", "schema",  "channel", "sequence",    "content",
                                      "record",    "package", "image",   "address",     "network",
                                      "server",    "too_large", "wrong_file", "storage",   "cancelled",
                                      "in_use",    "setup", "denied", "apt", "apt_source",
                                      "no_version", "refused", "needs_first", "armed", "other_device",
                                      "no_group",  "backup",    "held_back", "unverified", "port",
                                      "driver",    "no_board",  "other_chip", "secured",  "flash"};
static_assert(names.size() == static_cast<size_t>(Code::Flash) + 1);
} // namespace

const char *codeName(Code code) noexcept
{
    const auto i = static_cast<size_t>(code);
    return i < names.size() ? names[i] : "unknown";
}

std::optional<Code> codeFromName(std::string_view name) noexcept
{
    const auto *const found = std::ranges::find(names, name);
    return found == names.end() ? std::nullopt : std::optional(static_cast<Code>(found - names.begin()));
}

std::string nextStep(Code code)
{
    switch (code) {
    case Code::Newer: return "Update DriveLink first.";
    case Code::NoKey:
    case Code::UnknownKey:
    case Code::OldKey: return "Update DriveLink, which brings the current keys.";
    case Code::Envelope:
    case Code::Signature:
    case Code::Schema:
    case Code::Channel:
    case Code::Sequence:
    case Code::Content: return "Nothing was used from this list. Try again later, and report it if it stays.";
    case Code::Network: return "Check the connection to the internet and try again. A cut download goes on where it stopped.";
    case Code::Server:
    case Code::TooLarge:
    case Code::WrongFile: return "Try again later.";
    case Code::Storage: return "Check the free space and the rights of the folder.";
    case Code::InUse: return "Nothing was changed. Run it again when that is done.";
    case Code::Setup: return "Nothing was changed. DriveLink's website says how to install any version by hand.";
    case Code::Denied: return "Nothing was changed. Run it again and give the password of an administrator.";
    case Code::Apt: return "Look at /var/lib/drivelink/update/apt.log, and try again when apt works.";
    case Code::AptSource: return "Nothing was changed. Remove DriveLink's source from that file, and run it again.";
    case Code::Record:
    case Code::Package:
    case Code::Image: return "Use a firmware package or image of DriveLink.";
    case Code::Armed: return "Disarm the device and try again.";
    case Code::OtherDevice: return "Look at the new plan before you install.";
    case Code::NoGroup: return "Close another program that shows the device's values, or clear a group with sub-clear.";
    case Code::Backup: return "Nothing was installed. Repair the configuration, or go on without a backup.";
    case Code::HeldBack:
        return "Look at the device. Then confirm the new firmware, or restart the device to go back to the old one.";
    case Code::Port: return "Check the cable and the port's name, and close other programs that use the port.";
    case Code::Driver: return "The firmware of the board wasn't changed. An administrator of this computer can give the board its driver.";
    case Code::NoBoard:
        return "Check the cable. Hold the button BOOT, press RESET, release BOOT, and run the command again. On an STM32 they are BOOT0 and NRST.";
    case Code::OtherChip: return "Nothing was changed. Connect the board that the firmware is for.";
    case Code::Flash: return "Nothing was changed. Check the cable, and run the command again.";
    case Code::Secured: return "Nothing was changed. DriveLink has no firmware for a secured board.";
    case Code::Refused: return "Nothing was changed. Choose another version or file.";
    case Code::Address:
    case Code::Cancelled:
    case Code::NoVersion:
    case Code::NeedsFirst:
    case Code::Unverified: break;
    }
    return {};
}
} // namespace drivelink::update
