#pragma once

// The H723's reboot paths through the loader's handoff block.

#include "core_os/boot_info.hpp"

namespace target_stm32h723 {

/// An intentional reboot: the loader clears the startup guard and launches
/// the app again, or enters ROM DFU when rebootToLoaderNext() came first.
[[noreturn]] void rebootThroughLoader();

/// Make the next rebootThroughLoader() enter ROM DFU (REBOOT_TO_LOADER).
void rebootToLoaderNext();

/// Enter ROM DFU now (the K1 hold, or a clock failure).
[[noreturn]] void requestDfuAndReset();

/// MAJOR.MINOR.PATCH of a version string; unparsable parts read 0.
core_os::FirmwareVersion parseFirmwareVersion(const char *text);

} // namespace target_stm32h723
