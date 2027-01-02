#pragma once
#include "drivelink/update/updater.hpp"
namespace cli
{
// The update library as this program uses it. drivelink-cli has DriveLink's own index, keys and folders, and no way to
// take others (distribution/D-51). Only drivelink-cli-test, which is never shipped, reads them from its environment.
drivelink::update::Updater makeUpdater(const std::string &version);
// The same for updates of DriveLink itself.
struct UpdatePlaces
{
    drivelink::update::Source source;
    drivelink::update::Folders folders;
};
UpdatePlaces updatePlaces();
} // namespace cli
