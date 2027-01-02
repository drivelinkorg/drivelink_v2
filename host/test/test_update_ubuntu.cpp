// DriveLink's updates on Ubuntu (host/update/README.md, "On Ubuntu"): what both sides know of packages and apt's source,
// the helper's core with a stand-in for dpkg and apt, and the app's side with a stand-in for the helper. The real ones run in
// ubuntu_update_smoke.py.
#include "doctest.h"

#include "debian.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/package.hpp"
#include "json.hpp"
#include "monocypher-ed25519.h"
#include "record_json.hpp"
#include <algorithm>
#include <fstream>
#include <random>
#include <set>

#ifndef _WIN32
#include "app_setup.hpp"
#include "files.hpp"
#include "system_update.hpp"
#include <unistd.h>
#endif

namespace {
using namespace drivelink::update;
namespace fs = std::filesystem;
namespace protocol = drivelink::protocol;

const std::string kOld = "0.3.3-main.4+g4444444", kNew = "0.3.3-main.5+g5555555";
const debian::Release &noble() { return *debian::releaseNamed("24.04"); }
} // namespace

TEST_CASE("ubuntu: a version's name as a package, and back")
{
    CHECK(debian::packageVersion(kNew, noble()) == "0.3.3~main.5+g5555555~ubuntu24.04");
    CHECK(debian::appVersion("0.3.3~main.5+g5555555~ubuntu24.04") == kNew);
    CHECK(debian::appVersion("0.3.3~ubuntu26.04") == "0.3.3");
    for (const auto *const bad : {"", "0.3.3+g1234567~ubuntu24.04", "0.3.3~old~ubuntu24.04", "../x", "0.3.3~main.5~ubuntu24.04"}) {
        CHECK(debian::appVersion(bad).empty());
    }
}

TEST_CASE("ubuntu: the supported releases")
{
    const auto *const release = debian::releaseOf("PRETTY_NAME=\"Ubuntu 26.04\"\nVERSION_ID=\"26.04\"\nID=ubuntu\nID_LIKE=debian\n");
    REQUIRE(release);
    CHECK(release->codename == std::string("resolute"));
    CHECK_FALSE(debian::releaseOf("ID=ubuntu\nVERSION_ID=\"25.10\"\n"));
    CHECK_FALSE(debian::releaseOf("ID=linuxmint\nVERSION_ID=\"24.04\"\n"));
    CHECK_FALSE(debian::releaseOf(""));
}

TEST_CASE("ubuntu: which packages are DriveLink's")
{
    for (const auto *const name : {"drivelink", "drivelink-cli", "ros-jazzy-drivelink", "ros-lyrical-drivelink-hardware-interface"}) {
        CHECK(debian::isPackage(name));
    }
    for (const auto *const name : {"", "drivelinkx", "drivelink-", "drivelink--cli", "drivelink-c/i", "xdrivelink", "ros-drivelink", "ros-jazzy-other",
                                   "ros--drivelink", "ros-jazzy-drivelinks"}) {
        CHECK_FALSE(debian::isPackage(name));
    }
    const auto packages = debian::parsePackages("drivelink-cli\t1\tamd64\tii \ndrivelink\t1\tamd64\trc \ndrivelink-agent\t\tamd64\tun \n"
                                                "drivelink-evil/x\t1\tamd64\tii \nros-jazzy-drivelink\t2\tamd64\tiU \n");
    REQUIRE(packages.size() == 2);
    CHECK(packages[0].name == "drivelink-cli");
    CHECK(packages[1].version == "2");
    CHECK(debian::ownDepends("libc6 (>= 2.39), drivelink-cli (= 1), ros-jazzy-drivelink:any | x, drivelink-cli, drivelinkx\n") ==
          std::vector<std::string>{"drivelink-cli", "ros-jazzy-drivelink"});
}

TEST_CASE("ubuntu: apt's source is changed only when nothing else is in it")
{
    const auto text = debian::sourceText(Channel::Main, noble(), "/etc/apt/keyrings/x.asc");
    CHECK(text == "Types: deb\nURIs: https://drivelinkorg.github.io/drivelink_v2\nSuites: noble-main\nComponents: main\n"
                  "Signed-By: /etc/apt/keyrings/x.asc\n");
    CHECK(debian::readSource(text).ours);
    CHECK(debian::readSource(text).channel == Channel::Main);
    // As the website says to write it, also before the repository moved.
    const auto release = debian::readSource("# mine\nTypes: deb\nURIs: https://taruntom1.github.io/drivelink_v2/\nSuites: resolute\nComponents: main\nSigned-By:\n -----BEGIN\n .\n");
    CHECK(release.ours);
    CHECK(release.channel == Channel::Release);
    const auto off = debian::readSource("Enabled: no\n" + text);
    CHECK(off.ours);
    CHECK_FALSE(off.channel);
    CHECK_FALSE(debian::readSource(text + "\n" + debian::sourceText(Channel::Release, noble(), "k")).channel);
    const std::string other = "Types: deb\nURIs: https://example.org/apt\nSuites: noble\nComponents: main\n";
    for (const auto &foreign : {text + "\n" + other, other, text + "Trusted: yes\n", std::string("deb https://drivelinkorg.github.io/drivelink_v2 noble main\n"),
                                std::string("URIs: https://drivelinkorg.github.io/drivelink_v2 https://example.org\nSuites: noble\n"), std::string(" x\n")}) {
        CHECK_FALSE(debian::readSource(foreign).ours);
    }
    CHECK(debian::namesUs("my.sources", text));
    CHECK_FALSE(debian::namesUs("my.sources", "Enabled: no\n" + text));
    CHECK_FALSE(debian::namesUs("my.sources", other));
    CHECK_FALSE(debian::namesUs("my.sources.save", text));
    CHECK(debian::namesUs("sources.list", "deb [signed-by=/x] https://drivelinkorg.github.io/drivelink_v2 noble main\n"));
    CHECK_FALSE(debian::namesUs("sources.list", "# deb https://drivelinkorg.github.io/drivelink_v2 noble main\n"));
}

TEST_CASE("ubuntu: the lines between the app and its helper")
{
    debian::Frame file{debian::Frame::Kind::File, {}, 123};
    file.sha256.front() = 0xA5;
    const auto line = debian::frameLine(file);
    REQUIRE(line.size() < debian::kMaxFrameLine);
    const auto read = debian::parseFrame(line.substr(0, line.size() - 1));
    REQUIRE(read);
    CHECK((read->kind == file.kind && read->sha256 == file.sha256 && read->size == 123));
    CHECK(debian::parseFrame("index 5")->kind == debian::Frame::Kind::Index);
    CHECK(debian::parseFrame("end")->kind == debian::Frame::Kind::End);
    for (const auto &bad : {std::string(), std::string("index"), std::string("index -1"), std::string("index 5 "), std::string("index 99999999999999999999"),
                            std::string("file 5"), "file " + std::string(64, 'x') + " 5", "file " + std::string(63, 'a') + " 55", std::string("END")}) {
        CHECK_FALSE(debian::parseFrame(bad));
    }
}

#ifndef _WIN32
namespace {
std::string debOf(const std::string &package, const std::string &version)
{
    return package + "_" + debian::packageVersion(version, noble()) + "_" + debian::systemOf(noble()).arch + ".deb";
}
protocol::Sha256Digest hashOf(std::string_view text)
{
    protocol::Sha256 hash;
    hash.update({reinterpret_cast<const uint8_t *>(text.data()), text.size()});
    return hash.final();
}
std::string hexOf(std::string_view text)
{
    return debian::frameLine({debian::Frame::Kind::File, hashOf(text), 0}).substr(5, 64);
}
std::string contentOf(const std::string &package, const std::string &version) { return "deb " + package + " " + version; }

// A PC with DriveLink's packages, whose dpkg and apt are stand-ins, and the signed list of a channel.
struct Pc
{
    fs::path folder = fs::temp_directory_path() / ("drivelink-ubuntu-" + std::to_string(std::random_device{}()));
    std::map<std::string, std::string> installed{{"drivelink-cli", kOld}, {"drivelink-agent", kOld}};
    std::map<std::string, std::string> depends; // of a package, in every version
    std::set<std::string> listed{"drivelink-cli", "drivelink-agent", "ros-jazzy-drivelink", "ros-jazzy-drivelink-protocol"};
    std::string withdrawn; // the reason for kNew
    uint64_t sequence = 7;
    int apt_exit = 0;
    bool apt_works = true, agent_runs = true;
    mutable std::vector<std::vector<std::string>> calls;
    std::array<uint8_t, 64> secret{};
    PublicKey key{};
    size_t installs_told = 0;

    Pc()
    {
        std::array<uint8_t, 32> seed{1, 2, 3};
        crypto_ed25519_key_pair(secret.data(), key.data(), seed.data());
        fs::create_directories(folder / "apt/sources.list.d");
        fs::create_directories(folder / "apt/preferences.d");
        write("os-release", "ID=ubuntu\nVERSION_ID=\"24.04\"\n");
    }
    ~Pc()
    {
        std::error_code ignored;
        fs::remove_all(folder, ignored);
    }
    void write(const std::string &name, const std::string &text) const
    {
        fs::create_directories((folder / name).parent_path());
        std::ofstream(folder / name, std::ios::binary) << text;
    }
    std::string read(const std::string &name) const
    {
        std::ifstream file(folder / name, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), {}};
    }

    Json entry(const std::string &version) const
    {
        const auto system = debian::systemOf(noble());
        const auto download = [&](const std::string &package, bool address) {
            Json file{{"name", debOf(package, version)}, {"size", contentOf(package, version).size()}, {"sha256", hexOf(contentOf(package, version))}};
            file[address ? "url" : "role"] = address ? "https://example.org/" + package + ".deb" : "deb";
            return file;
        };
        Json files = Json::array(), downloads = Json::array(), ros = Json::array();
        for (const auto &package : listed) {
            if (debian::isRosPackage(package)) {
                ros.push_back(download(package, true));
            } else {
                files.push_back(download(package, false));
                downloads.push_back(download(package, true));
            }
        }
        const std::string channel = channelName(channelOf(version));
        const auto hash = version.find("+g");
        const auto commit = hash == version.npos ? std::string(40, '3') : version.substr(hash + 2) + std::string(33, '0');
        const Json record{{"schema", "1.0"}, {"kind", "app"}, {"name", system.name()}, {"version", version}, {"channel", channel},
                          {"commit", commit}, {"built", "2027-01-01T12:00:00Z"}, {"public", {{"allowed", true}}},
                          {"target", {{"os", "ubuntu"}, {"release", "24.04"}, {"arch", system.arch}}}, {"files", files},
                          {"speaks", {{"core", 15}, {"agent", 4}, {"aux_link", 4}, {"diag", 4}, {"app_descriptor", 2}}}};
        Json json{{"version", version}, {"commit", commit}, {"published", "2027-01-01T13:00:00Z"}, {"changelog", "x"}, {"ros", ros},
                  {"packages", Json::array({{{"record", record}, {"downloads", downloads}}})}};
        if (!withdrawn.empty() && version == kNew) {
            json["withdrawn"] = {{"reason", withdrawn}};
        }
        return json;
    }
    std::string index(Channel channel = Channel::Main) const
    {
        const auto versions = channel == Channel::Main ? Json::array({entry(kNew), entry(kOld)}) : Json::array({entry("0.3.2")});
        const auto text = Json{{"schema", "1.1"}, {"channel", channelName(channel)}, {"sequence", sequence},
                               {"published", "2027-01-01T13:00:00Z"}, {"versions", versions}}.dump();
        std::array<uint8_t, 64> signature{};
        crypto_ed25519_sign(signature.data(), secret.data(), reinterpret_cast<const uint8_t *>(text.data()), text.size());
        constexpr std::string_view digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string value;
        for (size_t i = 0; i < signature.size(); i += 3) {
            const auto byte = [&](size_t at) { return at < signature.size() ? uint32_t{signature[at]} : 0U; };
            const uint32_t bits = byte(i) << 16U | byte(i + 1) << 8U | byte(i + 2);
            for (size_t k = 0; k < 4; ++k) {
                value += i + k > signature.size() ? '=' : digits[bits >> (18U - 6U * k) & 63U];
            }
        }
        return Json{{"format", 1}, {"payload", text}, {"signature", {{"key", keyId(key)}, {"value", value}}}}.dump();
    }
    static std::string frame(const std::string &content)
    {
        return debian::frameLine({debian::Frame::Kind::File, hashOf(content), content.size()}) + content;
    }
    // What the app sends for these packages.
    std::string sent(const std::string &version, const std::vector<std::string> &packages, const std::string &list = {}) const
    {
        const auto file = list.empty() ? index(channelOf(version)) : list;
        auto text = debian::frameLine({debian::Frame::Kind::Index, {}, file.size()}) + file;
        for (const auto &package : packages) {
            text += frame(contentOf(package, version));
        }
        return text + "end\n";
    }

    ProgramResult run(const std::vector<std::string> &arguments, const fs::path &log)
    {
        calls.push_back(arguments);
        const auto &program = arguments.front();
        if (program.ends_with("dpkg-query")) {
            std::string text;
            for (const auto &[name, version] : installed) {
                text += name + "\t" + debian::packageVersion(version, noble()) + "\t" + debian::systemOf(noble()).arch + "\tii \n";
            }
            return {0, text};
        }
        if (program.ends_with("dpkg-deb")) {
            const auto name = fs::path(arguments.at(2)).filename().string();
            return {0, depends[name.substr(0, name.find('_'))]};
        }
        if (program.ends_with("systemctl")) {
            return {agent_runs ? 0 : 3, {}};
        }
        if (arguments.at(1) == "install") {
            std::ofstream(log) << "apt said why\n";
            for (const auto &word : arguments) {
                if (word.ends_with(".deb") && apt_works) {
                    const auto text = [&] {
                        std::ifstream file(word, std::ios::binary);
                        return std::string(std::istreambuf_iterator<char>(file), {});
                    }();
                    const auto space = text.find(' ', 4);
                    installed[text.substr(4, space - 4)] = text.substr(space + 1);
                }
            }
            return {apt_exit, {}};
        }
        return {100, {}}; // apt-get update, without a network
    }
    SystemUpdate helper()
    {
        Keys keys;
        keys.main.current = keys.release.current = key;
        return {{folder / "apt", folder / "state", folder / "os-release", folder / "log"},
                {keys, "release key", "main key"},
                [this](const auto &arguments, const fs::path &log) { return run(arguments, log); }};
    }
    bool install(const std::string &version, std::string input)
    {
        return helper().install(version, [&input](std::span<char> buffer) {
            const auto count = input.copy(buffer.data(), buffer.size());
            input.erase(0, count);
            return count;
        }, {.ready = {}, .install = [this] { ++installs_told; }});
    }
    bool aptRan() const
    {
        return std::ranges::any_of(calls, [](const auto &call) { return call.front().ends_with("apt-get"); });
    }
    // The refusal, before anything was changed.
    std::string refusal(const std::string &version, const std::string &input)
    {
        try {
            install(version, input);
        } catch (const UpdateError &error) {
            CHECK_FALSE(aptRan());
            CHECK_FALSE(fs::exists(folder / "state/incoming"));
            CHECK_FALSE(fs::exists(folder / "apt/keyrings"));
            return codeName(error.code);
        }
        return "installed";
    }
};
const std::vector<std::string> kBoth{"drivelink-cli", "drivelink-agent"};
const std::string kSource = "apt/sources.list.d/drivelink.sources", kBlock = "apt/preferences.d/drivelink-version-left";
} // namespace

TEST_CASE("ubuntu helper: a version is installed with one run of apt, and the way back")
{
    Pc pc;
    CHECK(pc.install(kNew, pc.sent(kNew, kBoth))); // the agent still runs the version before
    CHECK(pc.installs_told == 1);
    CHECK(pc.installed == std::map<std::string, std::string>{{"drivelink-cli", kNew}, {"drivelink-agent", kNew}});
    CHECK(pc.read(kSource).find("Suites: noble-main\n") != std::string::npos);
    CHECK(pc.read("apt/keyrings/drivelink-main-archive-keyring.asc") == "main key");
    CHECK(pc.read("state/previous") == "0.3.3~main.4+g4444444~ubuntu24.04\n");
    CHECK_FALSE(fs::exists(pc.folder / kBlock));
    CHECK_FALSE(fs::exists(pc.folder / "state/incoming"));
    const auto apt = std::ranges::find_if(pc.calls, [](const auto &call) { return call.size() > 2 && call[1] == "install"; });
    REQUIRE(apt != pc.calls.end());
    for (const auto *const word : {"-y", "--no-remove", "--allow-downgrades", "Dpkg::Options::=--force-confold"}) {
        CHECK(std::ranges::find(*apt, word) != apt->end());
    }

    pc.agent_runs = false;
    CHECK_FALSE(pc.install(kOld, pc.sent(kOld, kBoth)));
    CHECK(pc.installed.at("drivelink-cli") == kOld);
    CHECK(pc.read(kBlock).find("Pin: version 0.3.3~main.5+g5555555~ubuntu24.04\nPin-Priority: -1\n") != std::string::npos);
    CHECK_FALSE(fs::exists(pc.folder / "state/previous")); // no second step back
    CHECK(pc.read("state/left") == kNew + "\n");

    CHECK_FALSE(pc.install(kNew, pc.sent(kNew, kBoth)));
    CHECK_FALSE(fs::exists(pc.folder / kBlock));
    CHECK_FALSE(fs::exists(pc.folder / "state/left"));
}

TEST_CASE("ubuntu helper: an older release of the other channel isn't a step back")
{
    Pc pc;
    pc.write(kSource, debian::sourceText(Channel::Main, noble(), "k"));
    pc.install("0.3.2", pc.sent("0.3.2", kBoth));
    CHECK(pc.read(kSource).find("Suites: noble\n") != std::string::npos);
    CHECK(pc.read("apt/keyrings/drivelink-archive-keyring.asc") == "release key");
    CHECK_FALSE(fs::exists(pc.folder / kBlock));
}

TEST_CASE("ubuntu helper: the ROS packages and what they need come along")
{
    Pc pc;
    pc.installed["ros-jazzy-drivelink"] = kOld;
    pc.depends["ros-jazzy-drivelink"] = "ros-jazzy-drivelink-protocol (= 1), ros-jazzy-ros2-control";
    auto packages = kBoth;
    CHECK(pc.refusal(kNew, pc.sent(kNew, packages)) == "wrong_file"); // an installed one is missing
    packages.emplace_back("ros-jazzy-drivelink");
    CHECK(pc.refusal(kNew, pc.sent(kNew, packages)) == "wrong_file"); // and one that it needs
    packages.emplace_back("ros-jazzy-drivelink-protocol");
    pc.install(kNew, pc.sent(kNew, packages));
    CHECK(pc.installed.at("ros-jazzy-drivelink-protocol") == kNew);
}

TEST_CASE("ubuntu helper: nothing changes for what isn't signed, listed or complete")
{
    Pc pc;
    const auto good = pc.sent(kNew, kBoth);
    SUBCASE("a list that was changed") {
        auto list = pc.index();
        list.replace(list.find("main.5"), 6, "main.6");
        CHECK(pc.refusal(kNew, pc.sent(kNew, kBoth, list)) == "signature");
    }
    SUBCASE("a list of another key") {
        Pc other;
        std::array<uint8_t, 32> seed{9};
        crypto_ed25519_key_pair(other.secret.data(), other.key.data(), seed.data());
        CHECK(pc.refusal(kNew, pc.sent(kNew, kBoth, other.index())) == "unknown_key");
    }
    SUBCASE("a list that is older than the last one") {
        pc.install(kNew, good);
        pc.calls.clear();
        fs::remove_all(pc.folder / "apt/keyrings");
        pc.sequence = 6;
        CHECK(pc.refusal(kOld, pc.sent(kOld, kBoth)) == "sequence");
    }
    SUBCASE("a list of the other channel") { CHECK(pc.refusal("0.3.2", pc.sent("0.3.2", kBoth, pc.index())) == "channel"); }
    SUBCASE("a file that was changed") {
        auto bad = good;
        bad.replace(bad.rfind("deb drivelink-agent"), 3, "DEB");
        CHECK(pc.refusal(kNew, bad) == "wrong_file");
    }
    SUBCASE("a file that isn't listed") {
        CHECK(pc.refusal(kNew, good.substr(0, good.size() - 4) + Pc::frame("deb evil 1") + "end\n") == "wrong_file");
    }
    SUBCASE("the files of another version") { CHECK(pc.refusal(kNew, pc.sent(kOld, kBoth)) == "wrong_file"); }
    SUBCASE("a file twice") { CHECK(pc.refusal(kNew, pc.sent(kNew, {"drivelink-cli", "drivelink-cli"})) == "wrong_file"); }
    SUBCASE("a listed package that nothing needs") {
        CHECK(pc.refusal(kNew, pc.sent(kNew, {"drivelink-cli", "drivelink-agent", "ros-jazzy-drivelink"})) == "wrong_file");
    }
    SUBCASE("a package that the version doesn't have") {
        pc.installed["drivelink"] = kOld;
        CHECK(pc.refusal(kNew, good) == "no_version");
    }
    SUBCASE("a version that isn't listed") { CHECK(pc.refusal("0.3.3-main.9+g9999999", good) == "no_version"); }
    SUBCASE("a version that no channel has") { CHECK(pc.refusal("0.3.3+g1234567", good) == "no_version"); }
    SUBCASE("a withdrawn version") {
        pc.withdrawn = "It doesn't start.";
        CHECK(pc.refusal(kNew, pc.sent(kNew, kBoth)) == "refused");
    }
    SUBCASE("an app that stopped") {
        for (const auto length : {size_t{0}, size_t{5}, size_t{2000}, good.size() - 4, good.size() - 1}) {
            CHECK(pc.refusal(kNew, good.substr(0, length)) == "cancelled");
        }
    }
    SUBCASE("something else") {
        for (const auto *const text : {"hello\n", "end\n", "index 99999999999\n", "file x 5\n"}) {
            CHECK(pc.refusal(kNew, text) == "wrong_file");
        }
        CHECK(pc.refusal(kNew, std::string(5000, 'x')) == "wrong_file");
    }
    SUBCASE("another system") {
        pc.write("os-release", "ID=debian\nVERSION_ID=\"13\"\n");
        CHECK(pc.refusal(kNew, good) == "setup");
    }
    SUBCASE("a source that isn't DriveLink's alone") {
        for (const auto *const name : {"apt/sources.list.d/mine.list", "apt/sources.list", kSource.c_str()}) {
            pc.write(name, "deb https://drivelinkorg.github.io/drivelink_v2 noble main\n");
            CHECK(pc.refusal(kNew, good) == "apt_source");
            CHECK_THROWS_AS(pc.helper().setSource(Channel::Main), UpdateError);
            CHECK(pc.read(name) == "deb https://drivelinkorg.github.io/drivelink_v2 noble main\n");
            fs::remove(pc.folder / name);
        }
    }
    SUBCASE("another update that runs") {
        std::string inner;
        pc.helper().install(kNew, [&, input = good](std::span<char> buffer) mutable {
            if (inner.empty()) {
                inner = "asked";
                try {
                    pc.install(kNew, good);
                } catch (const UpdateError &error) {
                    inner = codeName(error.code);
                }
            }
            const auto count = input.copy(buffer.data(), buffer.size());
            input.erase(0, count);
            return count;
        }, {});
        CHECK(inner == "in_use");
    }
    SUBCASE("a lock that somebody else holds") { // it never waits for one, and only its owner can open them
        pc.install(kOld, pc.sent(kOld, kBoth));
        pc.calls.clear();
        for (const auto *const name : {"helper.lock", "main.lock"}) {
            const auto path = pc.folder / "state" / name;
            CHECK(fs::status(path).permissions() == (fs::perms::owner_read | fs::perms::owner_write));
            const FileLock held(path, {});
            CHECK_THROWS_AS(pc.install(kNew, good), UpdateError);
        }
        const FileLock held(pc.folder / "state/helper.lock", {});
        CHECK_THROWS_AS(pc.helper().setSource(Channel::Main), UpdateError);
        CHECK_FALSE(pc.aptRan());
    }
}

TEST_CASE("ubuntu helper: what apt doesn't read is in nobody's way")
{
    Pc pc;
    const std::string ours = "deb https://drivelinkorg.github.io/drivelink_v2 noble main\n";
    fs::create_directories(pc.folder / "apt/sources.list.d/backup.list");
    pc.write("apt/sources.list.d/backup/mine.list", ours);
    pc.write("apt/sources.list.d/mine.list.save", ours);
    CHECK(sourceInTheWay(pc.folder / "apt").empty());
    pc.write("apt/sources.list.d/mine.list", ours);
    CHECK(sourceInTheWay(pc.folder / "apt") == pc.folder / "apt/sources.list.d/mine.list");
    fs::permissions(pc.folder / "apt/sources.list.d/mine.list", fs::perms::none); // the app leaves it to the helper
    CHECK(sourceInTheWay(pc.folder / "apt").empty() == (::geteuid() != 0));
}

TEST_CASE("ubuntu helper: a full disk after the installation is no failure")
{
    Pc pc;
    fs::create_directories(pc.folder / "state/left/x"); // it can't be removed
    CHECK(pc.install(kNew, pc.sent(kNew, kBoth)));
    CHECK(pc.installed.at("drivelink-cli") == kNew);
}

TEST_CASE("ubuntu helper: apt's settings come back when apt installs nothing")
{
    Pc pc;
    const auto before = debian::sourceText(Channel::Release, noble(), "k");
    pc.write(kSource, before);
    pc.write(kBlock, "a block\n");
    pc.apt_works = false;
    pc.apt_exit = 100;
    try {
        pc.install(kNew, pc.sent(kNew, kBoth));
        FAIL("it was installed");
    } catch (const UpdateError &error) {
        CHECK(error.code == Code::Apt);
        CHECK(std::string(error.what()).find("apt said why") != std::string::npos);
    }
    CHECK(pc.read(kSource) == before);
    CHECK(pc.read(kBlock) == "a block\n");
    CHECK_FALSE(fs::exists(pc.folder / "apt/keyrings/drivelink-main-archive-keyring.asc"));
    CHECK_FALSE(fs::exists(pc.folder / "state/previous"));

    pc.apt_works = true; // but a script of a package failed
    CHECK_THROWS_AS(pc.install(kNew, pc.sent(kNew, kBoth)), UpdateError);
    CHECK(pc.read(kSource).find("noble-main") != std::string::npos);
}

TEST_CASE("ubuntu helper: the source alone")
{
    Pc pc;
    pc.helper().setSource(Channel::Main);
    CHECK(currentSource(pc.folder / "apt").channel == Channel::Main);
    pc.helper().setSource(Channel::Release);
    CHECK(currentSource(pc.folder / "apt").channel == Channel::Release);
    CHECK(pc.installed.at("drivelink-cli") == kOld);
}

TEST_CASE("ubuntu: an offer has the files of what is installed")
{
    Pc pc;
    Keys keys;
    keys.main.current = pc.key;
    const auto index = readIndex(pc.index(), Channel::Main, keys);
    const Installed here{{kOld, ownSpeaks(), debian::systemOf(noble())}, {}, {}, {}};
    const auto names = [](const std::vector<Download> &files) {
        std::set<std::string> found;
        std::ranges::transform(files, std::inserter(found, found.end()), [](const Download &file) { return file.name.substr(0, file.name.find('_')); });
        return found;
    };
    const auto offer = newestApp(index, here, {"drivelink-cli", "ros-jazzy-drivelink"});
    REQUIRE(offer);
    CHECK(offer->version == kNew);
    CHECK(names(offer->files) == std::set<std::string>{"drivelink-cli", "ros-jazzy-drivelink"});
    CHECK(names(offer->more) == std::set<std::string>{"drivelink-agent", "ros-jazzy-drivelink-protocol"});
    CHECK(offer->size() == contentOf("drivelink-cli", kNew).size() + contentOf("ros-jazzy-drivelink", kNew).size());
    CHECK_FALSE(newestApp(index, here, {"drivelink-cli", "ros-lyrical-drivelink"})); // no such package: nothing can be installed
    const auto build = newestApp(index, here); // a build folder
    REQUIRE(build);
    CHECK(names(build->files) == std::set<std::string>{"drivelink-cli", "drivelink-agent"});
}

// The app's side. The stand-in is a script: what it gets lands in files.
namespace {
struct Caller
{
    Pc pc;
    std::vector<AppFile> files;
    std::string index = std::string(300'000, 'i'); // more than a pipe holds
    explicit Caller(const std::string &script)
    {
        pc.write("helper.sh", script);
        const auto text = contentOf("drivelink-cli", kNew);
        pc.write("cli.deb", text);
        files = {{{debOf("drivelink-cli", kNew), {}, static_cast<uint32_t>(text.size()), hashOf(text)}, pc.folder / "cli.deb"}};
    }
    AppRun run(const CancelCheck &cancelled = {}) const
    {
        return runSetup({files, true, kNew, index, {"/bin/sh", (pc.folder / "helper.sh").string()}, false, {}, true, false, false}, cancelled);
    }
    std::pair<std::string, std::string> failure(const CancelCheck &cancelled = {}) const
    {
        try {
            run(cancelled);
        } catch (const UpdateError &error) {
            return {codeName(error.code), error.what()};
        }
        return {"done", ""};
    }
};
} // namespace

TEST_CASE("ubuntu app: the helper gets the list and the files, and tells how it went")
{
    const std::string ready = "echo '{\"phase\":\"ready\"}'\n", done = "echo '{\"ok\":true,\"agent\":true}'\n";
    Caller caller("");
    const auto expected = debian::frameLine({debian::Frame::Kind::Index, {}, caller.index.size()}) + caller.index +
                          Pc::frame(contentOf("drivelink-cli", kNew)) + "end\n";
    caller.pc.write("helper.sh", ready + "head -c " + std::to_string(expected.size()) + " > \"$0.got\"\necho \"$1 $2\" > \"$0.words\"\n" +
                                     "echo '{\"phase\":\"install\"}'\n" + done);
    const auto run = caller.run();
    CHECK(run.done);
    CHECK(run.restart_agent);
    CHECK(caller.pc.read("helper.sh.got") == expected);
    CHECK(caller.pc.read("helper.sh.words") == "install " + kNew + "\n");
}

TEST_CASE("ubuntu app: every way the helper can fail has its words")
{
    const auto failure = [](const std::string &script) { return Caller(script).failure(); };
    const auto refused = failure("echo '{\"phase\":\"ready\"}'\nhead -c 10 > /dev/null\necho '{\"ok\":false,\"code\":\"sequence\",\"error\":\"old\"}'\nexit 1\n");
    CHECK(refused == std::pair<std::string, std::string>{"sequence", "old"}); // also while it is still sent
    CHECK(failure("exit 126\n").first == "denied"); // as pkexec ends when its prompt is closed
    const auto denied = failure("echo 'Error executing command as another user: Not authorized' >&2\nexit 127\n");
    CHECK(denied.first == "denied");
    CHECK(denied.second.find("Not authorized") != std::string::npos);
    CHECK(failure("echo '{\"phase\":\"install\"}'\nexit 127\n").first == "apt"); // "nothing was changed" would be wrong
    CHECK(failure("echo broken\nexit 3\n").second.find("exit code 3): broken") != std::string::npos);
}

TEST_CASE("ubuntu app: it can be stopped until the helper has everything")
{
    const auto stop = [] { return true; };
    CHECK(Caller("exec sleep 20\n").failure(stop).first == "cancelled"); // at the password prompt
    CHECK(Caller("echo '{\"phase\":\"ready\"}'\nexec sleep 20\n").failure(stop).first == "cancelled");
    CHECK(Caller("echo '{\"phase\":\"install\"}'\nsleep 0.3\necho '{\"ok\":true}'\n").failure(stop).first == "done");
    // It had everything before it noticed.
    CHECK(Caller("trap '' TERM\nsleep 0.3\necho '{\"phase\":\"install\"}'\nsleep 0.3\necho '{\"ok\":true}'\n").failure(stop).first == "done");
}

TEST_CASE("ubuntu app: a file that went away during the password prompt ends it")
{
    const std::string script = "echo '{\"phase\":\"ready\"}'\ncat > /dev/null\n"; // waits for the end of what it gets
    Caller caller(script);
    fs::resize_file(caller.pc.folder / "cli.deb", 3);
    CHECK(caller.failure().first == "wrong_file");
    fs::remove(caller.pc.folder / "cli.deb");
    CHECK(caller.failure().first == "wrong_file");
    CHECK(Caller(script + "echo '{\"ok\":true}'\n").failure().first == "done"); // the app says that nothing more comes
}
#endif
