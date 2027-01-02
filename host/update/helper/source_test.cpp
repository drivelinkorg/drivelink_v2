// Of drivelink-update-helper-test alone, which is never packaged: the keys of a test. pkexec clears the environment, so they
// lie in files that only root can write.
#include "source.hpp"

#include <fstream>
#include <iterator>
#include <stdexcept>

drivelink::update::SystemSource helperSource()
{
    const auto text = [](const std::string &name) {
        std::ifstream file("/etc/drivelink-update-test/" + name, std::ios::binary);
        if (!file) {
            throw std::runtime_error("drivelink-update-helper-test needs " + name);
        }
        return std::string(std::istreambuf_iterator<char>(file), {});
    };
    return {.keys = drivelink::update::parseKeys(text("keys.json")),
            .release_key = text("release.asc"),
            .main_key = text("main.asc")};
}
