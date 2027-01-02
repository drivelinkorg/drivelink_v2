#pragma once
#include "drivelink/hwcaps/registry.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/error.hpp"
#include "drivelink/update/compatibility.hpp"
#include "drivelink/update/error.hpp"
#include <functional>
#include <string>
#include <utility>
#include <vector>

// Records and indexes of made-up versions, for the tests of host/update.
namespace update_fixture {
using namespace drivelink::update;
using drivelink::hwcaps::BoardId;
using drivelink::hwcaps::McuKind;

inline constexpr uint8_t kCore = drivelink::protocol::core_wire::kVersion;
inline constexpr uint8_t kOlderCore = 12; // v0.2.0 to v0.3.2, which update mode knows
inline constexpr uint8_t kAuxLink = 4;
inline const std::string kNow = "0.3.2", kNext = "0.3.3", kMain = "0.3.3-main.2982+g1234567";

struct Controller
{
    const char *image;
    bool aux;
    McuKind mcu;
    BoardId board;
    std::vector<Method> methods;
};
inline const std::vector<Controller> kControllers{
    {"esp32s3", false, McuKind::Esp32s3, BoardId::Esp32s3Devkit, {Method::SerialRom, Method::Ota}},
    {"stm32h723", false, McuKind::Stm32h723, BoardId::WeactMiniStm32h723, {Method::Dfu, Method::Ota}},
    {"f411_spi", true, McuKind::Stm32f411, BoardId::WeactBlackpillF411AuxSpi,
     {Method::Dfu, Method::AuxUpdate, Method::AuxRecover}},
    {"s3aux_spi", true, McuKind::Esp32s3, BoardId::Esp32s3AuxDevkitSpi, {Method::SerialRom}},
};
inline const Controller &kS3 = kControllers[0], &kH723 = kControllers[1], &kF411 = kControllers[2];

inline PackageRecord firmware(const Controller &controller, const std::string &version, uint8_t core = kCore)
{
    PackageRecord record;
    record.name = record.target.image = controller.image;
    record.version = version;
    record.channel = channelOf(version);
    record.public_allowed = true;
    record.target.aux = controller.aux;
    record.target.mcu = {static_cast<uint16_t>(controller.mcu), "mcu", {}};
    record.target.boards = {{static_cast<uint16_t>(controller.board), "board", "The board"}};
    record.methods = controller.methods;
    record.speaks.aux_link = kAuxLink;
    if (controller.aux) {
        record.target.bus = AuxBus{};
    } else {
        record.speaks.core = core;
        record.stores = Stores{{3, {2, 3}}, {1, {1}}};
    }
    return record;
}

inline PackageRecord app(const std::string &version, uint8_t core)
{
    PackageRecord record;
    record.kind = Kind::App;
    record.system = {"windows", "", "amd64"};
    record.name = record.system.name();
    record.version = version;
    record.speaks = {core, 4, kAuxLink, 4, 2};
    return record;
}

// `word` of each item, with spaces between.
template <typename List, typename Word> std::string wordsOf(const List &list, const Word &word)
{
    std::string text;
    for (const auto &item : list) {
        text += (text.empty() ? "" : " ") + word(item);
    }
    return text;
}

// An index with an app and the firmware of every controller in each version.
inline Index indexOf(const std::vector<std::pair<std::string, uint8_t>> &versions)
{
    Index index;
    for (const auto &[version, core] : versions) {
        IndexVersion entry;
        entry.version = version;
        entry.packages.push_back({"windows-amd64", app(version, core), {}});
        for (const auto &controller : kControllers) {
            entry.packages.push_back({controller.image, firmware(controller, version, core),
                                       {{std::string(controller.image) + ".zip", "http://127.0.0.1/" + version + "/" + controller.image, 2048, {}}}});
        }
        index.versions.push_back(entry);
    }
    return index;
}
// How a call ended: `ok`, a code, `connection`, or the message of another Error.
inline std::string outcome(const std::function<void()> &run)
{
    try {
        run();
    } catch (const UpdateError &error) {
        return codeName(error.code);
    } catch (const drivelink::Error &error) {
        return error.kind == drivelink::ErrorKind::Connection ? "connection" : error.what();
    }
    return "ok";
}
} // namespace update_fixture
