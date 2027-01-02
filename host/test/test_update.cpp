// host/update without a network: versions, records, the signed index, single images and the store of an index.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "../../protocol/test/ota_fixture.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/update/channel.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/package.hpp"
#include "monocypher-ed25519.h"
#include "url.hpp"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <random>

namespace {
using namespace drivelink::update;
using Json = nlohmann::json;
namespace fs = std::filesystem;
namespace p = drivelink::protocol;

const fs::path kVectors = fs::path(DRIVELINK_CHANNELS_DIR) / "vectors";

std::string slurp(const fs::path &path)
{
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file);
    return {std::istreambuf_iterator<char>(file), {}};
}

template <typename Work> std::string codeOf(Work &&work)
{
    try {
        work();
    } catch (const UpdateError &error) {
        CHECK(std::string(error.what()).size() > 5);
        return codeName(error.code);
    }
    return "ok";
}

struct TempFolder
{
    fs::path path = fs::temp_directory_path() / ("drivelink-update-" + std::to_string(std::random_device{}()));
    TempFolder() { fs::create_directories(path); }
    ~TempFolder()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

std::vector<uint8_t> bytesOf(std::string_view hex)
{
    std::vector<uint8_t> bytes;
    for (size_t i = 0; i < hex.size(); i += 2) {
        bytes.push_back(static_cast<uint8_t>(std::stoi(std::string(hex.substr(i, 2)), nullptr, 16)));
    }
    return bytes;
}

Index releaseIndex()
{
    const auto vectors = Json::parse(slurp(kVectors / "vectors.json"));
    return readIndex(slurp(kVectors / "release.json"), Channel::Release, parseKeys(vectors["keys"].dump()));
}
} // namespace

TEST_CASE("update: Ed25519 accepts the vectors of RFC 8032 and nothing near them")
{
    struct Vector
    {
        const char *key, *message, *signature;
    };
    // Section 7.1, tests 1 to 3.
    for (const auto &vector :
         {Vector{"d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
                 "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595"
                 "bbe24655141438e7a100b"},
          Vector{"3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
                 "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb43"
                 "02aeeb00d291612bb0c00"},
          Vector{"fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
                 "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716"
                 "ed28dc027beceea1ec40a"}}) {
        const auto key = bytesOf(vector.key);
        auto message = bytesOf(vector.message);
        auto signature = bytesOf(vector.signature);
        REQUIRE(signature.size() == 64);
        const auto check = [&] {
            return crypto_ed25519_check(signature.data(), key.data(), message.data(), message.size()) == 0;
        };
        CHECK(check());
        signature[40] ^= 1U;
        CHECK_FALSE(check());
        signature[40] ^= 1U;
        message.push_back(0);
        CHECK_FALSE(check());
    }
}

TEST_CASE("update: versions have the channels and the order of tools/version.py")
{
    CHECK(channelOf("0.3.3") == Channel::Release);
    CHECK(channelOf("0.3.3-main.2982+g1234567") == Channel::Main);
    for (const auto *dev : {"0.3.2+g1234567", "0.3.2+g1234567.dirty", "0.3.3-main.0+g1234567", "0.3.3-main.12+g123456",
                            "0.3.3-main.12+g1234567.dirty", "0.3.3-main.012+g1234567", "00.3.3", "0.3", "", "x",
                            "0.3.3-main.12+g123456G", "0.3.3 "}) {
        CAPTURE(dev);
        CHECK(channelOf(dev) == Channel::Dev);
    }
    const std::vector<std::string> order{"0.3.2", "0.3.3-main.999+gfffffff", "0.3.3-main.2975+g0000000", "0.3.3",
                                         "0.3.10", "0.4.0-main.3000+g0000000", "1.0.0",
                                         "99999999999999999999999.0.0"};
    for (size_t a = 0; a < order.size(); ++a) {
        for (size_t b = 0; b < order.size(); ++b) {
            CAPTURE(order[a]);
            CAPTURE(order[b]);
            CHECK((compareVersions(*parseVersion(order[a]), *parseVersion(order[b])) <=> 0) == (a <=> b));
        }
    }
    CHECK(compareVersions(*parseVersion("0.3.2+gabcdef0"), *parseVersion("0.3.2")) == 0);
    CHECK(parseVersion("0.3.3-main.5+g0000000")->sameNumbers(*parseVersion("0.3.3")));
    CHECK_FALSE(parseVersion("0.3.2")->sameNumbers(*parseVersion("0.3.3")));
    CHECK(sameNumbers("0.3.3", "0.3.3-main.5+g0000000"));
    CHECK_FALSE(sameNumbers("0.3.3", ""));
    CHECK(isOlder("0.3.3-main.5+g0000000", "0.3.3"));
    CHECK_FALSE(isOlder("0.3.3", "0.3.3"));
    CHECK_FALSE(isOlder("", "0.3.3"));
    CHECK_FALSE(parseVersion("3.2"));
}

TEST_CASE("update: every test vector of the channel index gives the result it names")
{
    const auto vectors = Json::parse(slurp(kVectors / "vectors.json"));
    const auto keys = parseKeys(vectors["keys"].dump());
    size_t files = 0;
    for (const auto &entry : fs::directory_iterator(kVectors)) {
        files += entry.path().filename() != "vectors.json" ? 1U : 0U;
    }
    CHECK(vectors["cases"].size() == files);

    for (const auto &expected : vectors["cases"]) {
        const auto name = expected["file"].get<std::string>();
        CAPTURE(name);
        const auto channel = *channelFromName(expected["channel"].get<std::string>());
        const ReaderMemory memory{expected["last_sequence"].get<uint64_t>(),
                                  expected["spare_seen"].is_null() ? "" : expected["spare_seen"].get<std::string>()};
        std::optional<Index> index;
        const auto code = codeOf([&] { index = readIndex(slurp(kVectors / name), channel, keys, memory); });
        CHECK(code == expected["result"].get<std::string>());
        if (!index) {
            continue;
        }
        CHECK(index->spare_key == (expected["key"] == "spare"));
        auto unreadable = Json::array();
        auto withdrawn = Json::array();
        for (const auto &version : index->versions) {
            if (version.withdrawn) {
                withdrawn.push_back(version.version);
            }
            for (const auto &package : version.packages) {
                if (!package.record) {
                    unreadable.push_back({version.version, package.name});
                }
            }
        }
        CHECK(unreadable == expected["unreadable"]);
        CHECK(withdrawn == expected.value("withdrawn", Json::array()));
    }
}

TEST_CASE("update: an index is read whole")
{
    const auto index = releaseIndex();
    CHECK(index.channel == Channel::Release);
    CHECK(index.sequence == 7);
    CHECK(index.publishedAt() == std::chrono::sys_days(std::chrono::year(2027) / 1 / 1) + std::chrono::hours(13));
    REQUIRE(index.versions.size() == 2);
    CHECK(index.version("0.3.3") == &index.versions[1]);
    CHECK_FALSE(index.version("0.3.2"));
    const auto &entry = index.versions[0];
    CHECK(entry.version == "0.4.0");
    CHECK(entry.changelog == "Fixes and a \xC2\xB5 sign.\n");
    REQUIRE(entry.package("esp32s3"));
    const auto &firmware = *entry.package("esp32s3")->record;
    CHECK(firmware.kind == Kind::Firmware);
    CHECK_FALSE(firmware.target.aux);
    CHECK(firmware.target.mcu == NamedId{1, "esp32s3", ""});
    REQUIRE(firmware.target.boards.size() == 1);
    CHECK(firmware.target.boards[0].title == "ESP32-S3-DevKitC-1 (N16R8)");
    REQUIRE(firmware.file("app"));
    CHECK(firmware.file("app")->address == 0x20000U);
    CHECK_FALSE(firmware.file("loader"));
    CHECK(firmware.methods == std::vector{Method::SerialRom, Method::Ota});
    CHECK(firmware.needs.flash_mb == uint8_t{4});
    CHECK(firmware.speaks == Speaks{15, {}, 4, 4, 2});
    CHECK(firmware.stores->layout == StoredFormat{3, {2, 3}});
    CHECK(entry.package("ubuntu24.04-arm64")->record->system == System{"ubuntu", "24.04", "arm64"});
    CHECK(entry.package("ubuntu24.04-arm64")->downloads.size() == 2);
}

TEST_CASE("update: this build has its schemas and keys")
{
    CHECK_NOTHROW(builtInKeys());
    CHECK(codeOf([] { (void)parseRecord("{}"); }) == "record");
    CHECK(codeOf([] { (void)parseRecord("[1"); }) == "record");
    CHECK(codeOf([] { (void)parseRecord(R"({"schema": "2.0"})"); }) == "newer");
    // Nesting or a name that would use up the stack of a recursive reader.
    CHECK(codeOf([] { (void)parseRecord(std::string(200000, '[')); }) == "record");
    CHECK(codeOf([] { (void)parseRecord(R"({"schema": "1.0", "name": ")" + std::string(200000, 'a') + "\"}"); }) == "record");
}

TEST_CASE("update: only https addresses are good, and plain http to this PC when asked for")
{
    CHECK(parseUrl("https://example.com/a?b=c#d", false).text() == "https://example.com:443/a?b=c");
    CHECK(parseUrl("https://example.com", false).text() == "https://example.com:443/");
    CHECK(parseUrl("https://example.com:8443?x", false).text() == "https://example.com:8443/?x");
    CHECK(parseUrl("http://127.0.0.1:80/a", true).thisPc());
    CHECK(parseUrl("http://[::1]:81/a", true).text() == "http://[::1]:81/a");
    for (const auto *bad : {"http://127.0.0.1/a", "http://example.com/a", "ftp://example.com/a", "example.com/a", "",
                            "https://", "https://user@example.com/", "https://example.com:0/", "https://example.com:99999/",
                            "https://example.com:8x/", "https://exa mple.com/", "https://example.com/\r\nHost: x",
                            "https://example.com\\@other.com/", "https://[::1/"}) {
        CAPTURE(bad);
        CHECK(codeOf([bad] { (void)parseUrl(bad, false); }) == "address");
    }
    // A plain address stays refused for any other host, however it is written.
    for (const auto *bad : {"http://example.com/", "http://127.0.0.1.example.com/", "http://127.0.0.1@example.com/",
                            "http://localhost/", "http://127.0.0.2/"}) {
        CAPTURE(bad);
        CHECK(codeOf([bad] { (void)parseUrl(bad, true); }) == "address");
    }
    const auto from = parseUrl("https://example.com/a/b", false);
    CHECK(redirected(from, "/c", false).text() == "https://example.com:443/c");
    CHECK(redirected(from, "https://other.com/c", false).text() == "https://other.com:443/c");
    for (const auto *bad : {"http://example.com/c", "//other.com/c", "c", ""}) {
        CAPTURE(bad);
        CHECK(codeOf([&from, bad] { (void)redirected(from, bad, false); }) == "address");
    }
}

TEST_CASE("update: the store keeps the last index and refuses an older one, also after a restart")
{
    const TempFolder folder;
    const auto vectors = Json::parse(slurp(kVectors / "vectors.json"));
    const auto keys = parseKeys(vectors["keys"].dump());
    const auto open = [&] { return ChannelStore(folder.path / "state", keys); };
    CHECK_FALSE(open().last(Channel::Main));

    CHECK(open().accept(Channel::Main, slurp(kVectors / "main.json")).sequence == 7);
    REQUIRE(open().last(Channel::Main));
    CHECK(open().last(Channel::Main)->versions.size() == 2);
    CHECK_FALSE(open().last(Channel::Release));
    CHECK(open().memory(Channel::Main).spare_seen.empty());

    // A refused index leaves the kept one as it is.
    CHECK(codeOf([&] { open().accept(Channel::Main, slurp(kVectors / "changed.json")); }) == "signature");
    CHECK(open().last(Channel::Main));
    // The spare key retires the current one for good.
    CHECK(open().accept(Channel::Main, slurp(kVectors / "spare-key.json")).spare_key);
    CHECK(codeOf([&] { open().accept(Channel::Main, slurp(kVectors / "main.json")); }) == "old_key");
    CHECK(open().last(Channel::Main)->spare_key);

    // A build with other keys doesn't use the kept index.
    CHECK_FALSE(ChannelStore(folder.path / "state", Keys{}).last(Channel::Main));
    CHECK(codeOf([&] { ChannelStore(folder.path / "state", Keys{}).refresh(Channel::Main); }) == "no_key");

    // A state with a higher sequence, as after a newer index.
    auto state = Json::parse(slurp(folder.path / "state" / "main.json"));
    state["sequence"] = 8;
    std::ofstream(folder.path / "state" / "main.json") << state;
    CHECK(codeOf([&] { open().accept(Channel::Main, slurp(kVectors / "spare-key.json")); }) == "sequence");
    // One that can't be read now is no reason to forget it.
    fs::create_directories(folder.path / "state" / "release.json");
    CHECK(codeOf([&] { (void)open().last(Channel::Release); }) == "storage");
    CHECK(codeOf([&] { open().accept(Channel::Release, slurp(kVectors / "release.json")); }) == "storage");
    // A damaged state counts as none.
    std::ofstream(folder.path / "state" / "main.json") << "{\"sequence\": 8";
    CHECK_FALSE(open().last(Channel::Main));
    CHECK(open().accept(Channel::Main, slurp(kVectors / "main.json")).sequence == 7);
}

namespace {
namespace hw = drivelink::hwcaps;

FileBytes rawImage(hw::McuKind mcu, hw::BoardId board, std::string_view version, std::string_view image)
{
    auto descriptor = p::appDescriptorPlaceholder(
        {static_cast<uint8_t>(mcu), static_cast<uint16_t>(board), 1, version, image});
    for (size_t i = 0; i < 32; ++i) { // the build ID and the ELF's SHA-256, as the stamping tool writes them
        descriptor[56 + i] = static_cast<uint8_t>(i + 1);
        if (i < 8) {
            descriptor[48 + i] = static_cast<uint8_t>(i + 1);
        }
    }
    FileBytes bytes(4096, 0x5A);
    std::ranges::copy(descriptor, bytes.begin() + 512);
    return bytes;
}
} // namespace

TEST_CASE("update: a single image tells its board, and its core version only when something knows it")
{
    const auto index = releaseIndex();
    const auto own = ownSpeaks();
    CHECK(own.core == p::core_wire::kVersion);
    const KnownBuilds known{{&index}, "0.3.2+gabcdef0", own};

    const auto s3 = openImage(otaFixture(), known);
    CHECK_FALSE(s3.record.target.aux);
    CHECK(s3.record.version == "native-candidate");
    CHECK_FALSE(s3.record.speaks.core);
    CHECK(s3.record.methods == std::vector{Method::Ota});

    const auto h723 = [&](std::string_view version, std::string_view image) {
        return openImage(rawImage(hw::McuKind::Stm32h723, hw::BoardId::WeactMiniStm32h723, version, image), known).record;
    };
    CHECK(h723("0.3.2+gabcdef0", "stm32h723").speaks == own); // this app's own build
    CHECK_FALSE(h723("0.3.2+gabcdef1", "stm32h723").speaks.core);
    CHECK(h723("0.4.0", "esp32s3").speaks.core == uint8_t{15}); // a version of the index
    CHECK_FALSE(h723("0.4.1", "esp32s3").speaks.core);

    const auto f411 = [&](hw::BoardId board, std::string_view image) {
        return openImage(rawImage(hw::McuKind::Stm32f411, board, "0.4.0", image), known);
    };
    const auto app = f411(hw::BoardId::WeactBlackpillF411AuxI2c, "f411_i2c_100khz");
    CHECK(app.record.target.aux);
    CHECK(app.record.target.bus == AuxBus{true, 100000});
    CHECK(app.record.methods == std::vector{Method::AuxUpdate});
    CHECK_FALSE(app.bootloader);
    const auto bootloader = f411(hw::BoardId::WeactBlackpillF411AuxSpi, "f411_boot_spi");
    CHECK(bootloader.bootloader);
    CHECK(bootloader.record.methods == std::vector{Method::AuxRecover});

    const auto refused = [&](FileBytes bytes) { return codeOf([&] { (void)openImage(std::move(bytes), known); }); };
    CHECK(refused({}) == "image");
    CHECK(refused(FileBytes(5000, 1)) == "image");
    CHECK(refused(otaFixture(4096, 1, 999)) == "image");                                                  // unknown board
    CHECK(refused(rawImage(hw::McuKind::Esp32s3, hw::BoardId::WeactMiniStm32h723, "0.4.0", "x")) == "image"); // another MCU
    auto cut = otaFixture();
    cut.resize(cut.size() - 16);
    CHECK(refused(cut) == "image");
}
