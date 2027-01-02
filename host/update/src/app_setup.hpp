#pragma once
#include "drivelink/update/app_update.hpp"

// The part of an app update that only one system has.
namespace drivelink::update {
struct SetupCall
{
    const std::vector<AppFile> &files; // Windows: the setup
    bool check = true;                 // Windows: false for a kept setup, which no index describes
    std::string version, index;        // Ubuntu: what the helper needs to check the files itself
    std::vector<std::string> helper;   // Ubuntu: Source::helper and Source::terminal
    bool terminal = false;
    std::filesystem::path log;
    bool all_users = false, back = false, start_app = false;
};
AppRun runSetup(const SetupCall &call, const CancelCheck &cancelled);
// Ubuntu: DriveLink's packages that a downloaded one needs.
std::vector<std::string> neededBy(const std::filesystem::path &package);
std::filesystem::path ownProgram(); // Windows alone; empty when it isn't known
inline constexpr const char *kAptLog = "/var/lib/drivelink/update/apt.log";
} // namespace drivelink::update
