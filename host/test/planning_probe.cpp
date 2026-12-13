#include "drivelink/planning_data.hpp"
#include <iostream>

int main(int argc, char **argv)
{
    using namespace drivelink;
    if (argc < 2 || argc > 4) { return 2; }
    const auto catalogue = loadPlanningCatalogue(argv[1], argc == 4 ? argv[3] : "");
    if (!catalogue)
    {
        std::cerr << catalogue.error().path << ": " << catalogue.error().message << '\n';
        return 3;
    }
    if (argc < 3 || std::string_view(argv[2]).empty()) { return 0; }
    try
    {
        Session session(argv[2]);
        Client client(session);
        const auto snapshot = DeviceModel(client).snapshotShared();
        const auto match = verifyPlanningDevice(*catalogue, *snapshot);
        if (!match)
        {
            std::cerr << match.error().path << ": " << match.error().message << '\n';
            return 4;
        }
        std::cout << hwcaps::nameOf((*match)->id) << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 5;
    }
}
