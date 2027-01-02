// Of drivelink-cli-test alone: an index, keys and folders of a test, from its environment.
#include "update_source.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>
namespace cli
{
using namespace drivelink;
namespace
{
std::string setting(const char *name)
{
    const char *value = std::getenv(name);
    if (!value) { throw std::runtime_error(std::string("drivelink-cli-test needs ") + name); }
    return value;
}
} // namespace
UpdatePlaces updatePlaces()
{
    std::ifstream file(setting("DRIVELINK_TEST_KEYS"), std::ios::binary);
    const auto base = setting("DRIVELINK_TEST_INDEX");
    update::Source source{.keys = update::parseKeys(std::string(std::istreambuf_iterator<char>(file), {})),
                          .address = [base](update::Channel channel) {
                              return base + "/" + update::channelName(channel) + ".json";
                          },
                          // An index takes only https addresses, and the test's server has no certificate.
                          .moved = [base](const std::string &url) {
                              const std::string site = "https://test.invalid";
                              return url.starts_with(site) ? base + url.substr(site.size()) : url;
                          },
                          .terminal = true};
    source.http.plain_http_to_this_pc = setting("DRIVELINK_TEST_PLAIN_HTTP") == "1";
    const std::filesystem::path folder(setting("DRIVELINK_TEST_FOLDER"));
    return {source, {folder / "cache", folder / "state", folder / "backups"}};
}
update::Updater makeUpdater(const std::string &version)
{
    const auto places = updatePlaces();
    // An emulator or a fake loader is at a TCP port, and nobody presses its buttons for a minute.
    const char *const patience = std::getenv("DRIVELINK_TEST_PATIENCE_S");
    static const auto methods = update::makeMethods({.tcp = true, .patience = std::chrono::seconds(patience ? std::stoi(patience) : 60)});
    return update::Updater(update::ownApp(version), places.source, places.folders, methods);
}
} // namespace cli
