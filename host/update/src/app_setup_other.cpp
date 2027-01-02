#include "app_setup.hpp"
#include "drivelink/update/error.hpp"

// Ubuntu's packages are installed by a helper of DU10b.
namespace drivelink::update {
void runSetup(const SetupCall & /*call*/, const CancelCheck & /*cancelled*/)
{
    throw UpdateError(Code::Setup, "DriveLink can't update itself on this system");
}

std::optional<System> appSystem() { return std::nullopt; }

std::filesystem::path ownProgram() { return {}; }

AppWindowMark::AppWindowMark() = default;
AppWindowMark::~AppWindowMark() = default;
bool AppWindowMark::othersOpen() { return false; }
bool AppWindowMark::anyOpen() { return false; }
} // namespace drivelink::update
