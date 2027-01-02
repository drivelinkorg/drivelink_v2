#include "update_source.hpp"
namespace cli
{
using namespace drivelink;
update::Updater makeUpdater(const std::string &version) { return update::Updater(update::ownApp(version)); }
UpdatePlaces updatePlaces() { return {{.terminal = true}, update::userFolders()}; }
} // namespace cli
