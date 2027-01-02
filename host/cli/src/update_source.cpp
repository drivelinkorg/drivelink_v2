#include "update_source.hpp"
namespace cli
{
using namespace drivelink;
update::Updater makeUpdater(const std::string &version) { return update::Updater(update::ownApp(version)); }
UpdatePlaces updatePlaces() { return {{}, update::userFolders()}; }
} // namespace cli
