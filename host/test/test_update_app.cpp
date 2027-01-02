// host/update's part for the app itself (distribution/design.md, §14), without a setup: app_update_smoke.py runs real ones.
#include "doctest.h"

#include "drivelink/update/app_update.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/package.hpp"
#include <fstream>
#include <random>

namespace {
using namespace drivelink::update;
namespace fs = std::filesystem;

const std::string kMain1 = "0.3.3-main.1+g1111111", kMain2 = "0.3.3-main.2+g2222222", kMain3 = "0.3.3-main.3+g3333333";
const System kWindows{"windows", "", "amd64"};

IndexVersion appVersion(const std::string &version, const System &system = kWindows)
{
    PackageRecord record;
    record.kind = Kind::App;
    record.system = system;
    record.name = system.name();
    record.version = version;
    IndexVersion entry;
    entry.version = version;
    entry.changelog = "- " + version;
    entry.packages.push_back({record.name, record, {{"setup.exe", "https://example.org/setup.exe", 5, {}}}});
    return entry;
}
Index indexOf(Channel channel, std::vector<IndexVersion> versions)
{
    Index index;
    index.channel = channel;
    index.versions = std::move(versions);
    return index;
}
std::string offered(const Index &index, const std::string &installed)
{
    const auto offer = newestApp(index, {{installed, ownSpeaks(), kWindows}, {}, {}, {}});
    return offer ? offer->version + (offer->older ? " older" : "") : "none";
}

struct TempCopy
{
    fs::path folder = fs::temp_directory_path() / ("drivelink-copy-" + std::to_string(std::random_device{}()));
    TempCopy() { fs::create_directories(folder / "setup"); }
    ~TempCopy()
    {
        std::error_code ignored;
        fs::remove_all(folder, ignored);
    }
    void write(const std::string &name, const std::string &text) const { std::ofstream(folder / name, std::ios::binary) << text; }
};
} // namespace

TEST_CASE("app update: the newest version of a channel is offered, and an older one only from another channel")
{
    const auto main = indexOf(Channel::Main, {appVersion(kMain3), appVersion(kMain2), appVersion(kMain1)});
    CHECK(offered(main, kMain1) == kMain3);
    CHECK(offered(main, kMain3) == "none");
    CHECK(offered(main, "0.3.3-main.9+g9999999") == "none"); // newer than the channel: it was withdrawn or this index is old
    CHECK(offered(main, "0.3.2") == kMain3);
    CHECK(offered(main, "0.3.3") == kMain3 + " older"); // the user chose the other channel
    CHECK(offered(main, "0.3.2+g1234567.dirty") == kMain3);

    const auto release = indexOf(Channel::Release, {appVersion("0.3.2"), appVersion("0.3.1")});
    CHECK(offered(release, "0.3.1") == "0.3.2");
    CHECK(offered(release, "0.3.2") == "none");
    CHECK(offered(release, kMain1) == "0.3.2 older");
    CHECK(offered(indexOf(Channel::Release, {}), "0.3.1") == "none");
}

TEST_CASE("app update: what can't be installed here is passed over")
{
    auto withdrawn = appVersion(kMain3);
    withdrawn.withdrawn = "It doesn't start.";
    auto unreadable = appVersion(kMain3);
    unreadable.packages[0].record.reset();
    for (const auto &first : {withdrawn, unreadable, appVersion(kMain3, {"ubuntu", "26.04", "amd64"}), IndexVersion{kMain3, {}, {}, {}, {}, {}, {}}}) {
        CHECK(offered(indexOf(Channel::Main, {first, appVersion(kMain2)}), kMain1) == kMain2);
        CHECK(offered(indexOf(Channel::Main, {first}), kMain1) == "none");
    }
    // Who has a withdrawn version keeps it until a newer one comes (distribution/D-44).
    CHECK(offered(indexOf(Channel::Main, {withdrawn, appVersion(kMain2)}), kMain3) == "none");
}

TEST_CASE("app update: an installed copy is known by what its setup wrote")
{
    const TempCopy copy;
    CHECK_FALSE(readAppCopy(copy.folder)); // a build folder
    copy.write("setup/kept.ini", "[setup]\r\nscope=all\r\ncurrent=" + kMain2 + "\r\nprevious=" + kMain1 + "\r\nleft=" + kMain3 + "\r\n");
    auto found = readAppCopy(copy.folder);
    REQUIRE(found);
    CHECK(found->version == kMain2);
    CHECK(found->previous.empty()); // its setup is gone
    CHECK(found->left == kMain3);
    CHECK(found->all_users);
    try {
        AppInstaller(*found, {{}, copy.folder / "state", {}}).goBack(false);
        FAIL("it went back to nothing");
    } catch (const UpdateError &error) {
        CHECK(error.code == Code::Setup);
    }

    copy.write("setup/DriveLink-" + kMain1 + "-setup.exe", "setup");
    found = readAppCopy(copy.folder);
    REQUIRE(found);
    CHECK(found->previous == kMain1);
    CHECK(found->setupOf(kMain1).filename() == "DriveLink-" + kMain1 + "-setup.exe");

    copy.write("setup/kept.ini", "[setup]\ncurrent=" + kMain2 + "\nprevious=0.3.1/../../evil\n");
    found = readAppCopy(copy.folder);
    REQUIRE(found);
    CHECK(found->previous.empty());
    CHECK_FALSE(found->all_users);
    for (const auto *const bad : {"", "[setup]\n", "current=\n", "current=..\\x\n", "xcurrent=0.3.2\n"}) {
        copy.write("setup/kept.ini", bad);
        CHECK_FALSE(readAppCopy(copy.folder));
    }
}

TEST_CASE("app update: the next start learns once what the update did")
{
    const TempCopy state;
    CHECK_FALSE(AppInstaller::takeResult(state.folder, kMain2));
    for (const auto &running : {kMain2, kMain1}) {
        state.write("app-update.json", R"({"from":")" + kMain1 + R"(","to":")" + kMain2 + "\"}");
        const auto result = AppInstaller::takeResult(state.folder, running);
        REQUIRE(result);
        CHECK(result->from == kMain1);
        CHECK(result->to == kMain2);
        CHECK(result->done == (running == kMain2));
        CHECK_FALSE(AppInstaller::takeResult(state.folder, running));
    }
    state.write("app-update.json", R"({"from":1})");
    CHECK_FALSE(AppInstaller::takeResult(state.folder, kMain2));
}

TEST_CASE("app update: a setup that isn't the one of the index is never started")
{
    const TempCopy copy;
    copy.write("setup.exe", "other bytes");
    const AppInstaller installer({copy.folder, kMain1, {}, {}, false}, {copy.folder / "cache", copy.folder / "state", {}},
                                 Source{.helper = {(copy.folder / "no helper").string()}});
    AppOffer offer;
    offer.version = kMain2;
    offer.files = {{"setup.exe", "https://example.org/setup.exe", 11, {}}};
    try {
        installer.install(offer, {{offer.files.front(), copy.folder / "setup.exe"}}, true);
        FAIL("it was started");
    } catch (const UpdateError &error) {
#ifdef _WIN32
        CHECK(error.code == Code::WrongFile);
#else
        CHECK(error.code == Code::Setup); // there is no helper
#endif
    }
    CHECK_FALSE(AppInstaller::takeResult(copy.folder / "state", kMain2)); // nothing was started
}
