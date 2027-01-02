#pragma once
#include "drivelink/client.hpp"
#include <chrono>
#include <filesystem>
#include <string>

// The configuration of a device, saved before its firmware changes (distribution/D-14, distribution/D-33). `config apply --reset-defaults` and the Firmware page restore it.
namespace drivelink::update {
// The configuration as YAML, with the device's ID. It is the one that SAVE would write, so changes that aren't saved
// are in it. Throws UpdateError(Backup) when it can't be written down, and Error.
std::string readConfiguration(Client &client);
// A new name in `folder`, from the device's name and ID, its version and the time.
std::filesystem::path backupPath(const std::filesystem::path &folder, const DeviceInfo &info,
                                 std::chrono::sys_seconds time);
// Makes the folder. Never writes over a file. Throws UpdateError(Backup).
void writeBackup(const std::filesystem::path &path, const std::string &yaml);
} // namespace drivelink::update
