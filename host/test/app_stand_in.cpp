// Stands in for the programs of DriveLink in the small setups of app_update_smoke.py. It adds a line to the file that
// DRIVELINK_TEST_TRACE names: the version that lies beside it, then its arguments. With --stay it runs until its input ends.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

int main(int argc, char **argv)
{
    const auto folder = std::filesystem::path(argv[0]).parent_path();
    std::string version;
    std::getline(std::ifstream(folder / "version.txt") >> std::ws, version);
    if (const char *const trace = std::getenv("DRIVELINK_TEST_TRACE")) {
        std::ofstream file(trace, std::ios::app);
        file << version;
        for (int i = 1; i < argc; ++i) {
            file << ' ' << argv[i];
        }
        file << '\n';
    }
    if (argc > 1 && std::string(argv[1]) == "--stay") {
        std::cout << "READY" << std::endl;
        std::cin.get();
    }
    return 0;
}
