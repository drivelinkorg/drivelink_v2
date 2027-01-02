#pragma once
#include "drivelink/update/app_update.hpp"

// The part of an app update that only one system has.
namespace drivelink::update {
struct SetupCall
{
    std::filesystem::path setup;
    const Download *expected = nullptr; // checked while the file is held
    std::filesystem::path log;
    bool all_users = false, back = false, start_app = false;
};
// Returns when the setup runs and waits for this program to end.
void runSetup(const SetupCall &call, const CancelCheck &cancelled);
std::filesystem::path ownProgram(); // empty when the app can't update itself here
} // namespace drivelink::update
