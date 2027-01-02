#pragma once
#include "drivelink/update/method.hpp"

namespace drivelink::update {
// An ESP32-S3, main or aux, over its serial port and the loader in its ROM (distribution/design.md, §10).
std::unique_ptr<const UpdateMethod> makeSerialRom(const MethodSettings &settings);

// The name and the version of the app that starts, from the flash's partition table on. `read` reads the flash. Nothing for a
// flash that is blank or has something else.
struct InstalledImage
{
    uint16_t board = 0;
    std::string image, version;
};
std::optional<InstalledImage> findInstalledImage(const std::function<std::vector<uint8_t>(uint32_t address, uint32_t size)> &read);
} // namespace drivelink::update
