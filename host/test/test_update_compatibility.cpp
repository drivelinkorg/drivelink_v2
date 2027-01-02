// The compatibility check of host/update (distribution/design.md, §8): one table of cases for all controllers.
#include "doctest.h"

#include "drivelink/hwcaps/registry.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/update/compatibility.hpp"
#include "drivelink/update/package.hpp"
#include <algorithm>
#include <functional>
#include <stdexcept>

namespace {
using namespace drivelink::update;
using drivelink::hwcaps::BoardId;
using drivelink::hwcaps::McuKind;

constexpr uint8_t kCore = drivelink::protocol::core_wire::kVersion;
constexpr uint8_t kOlderCore = 12; // v0.2.0 to v0.3.2, which update mode knows
constexpr uint8_t kAuxLink = 4;
const std::string kNow = "0.3.2", kNext = "0.3.3", kMain = "0.3.3-main.2982+g1234567";

struct Controller
{
    const char *image;
    bool aux;
    McuKind mcu;
    BoardId board;
    std::vector<Method> methods;
};
const std::vector<Controller> kControllers{
    {"esp32s3", false, McuKind::Esp32s3, BoardId::Esp32s3Devkit, {Method::SerialRom, Method::Ota}},
    {"stm32h723", false, McuKind::Stm32h723, BoardId::WeactMiniStm32h723, {Method::Dfu, Method::Ota}},
    {"f411_spi", true, McuKind::Stm32f411, BoardId::WeactBlackpillF411AuxSpi,
     {Method::Dfu, Method::AuxUpdate, Method::AuxRecover}},
    {"s3aux_spi", true, McuKind::Esp32s3, BoardId::Esp32s3AuxDevkitSpi, {Method::SerialRom}},
};
const Controller &kS3 = kControllers[0], &kH723 = kControllers[1], &kF411 = kControllers[2];

PackageRecord firmware(const Controller &controller, const std::string &version, uint8_t core = kCore)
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
    if (!controller.aux) {
        record.speaks.core = core;
        record.stores = Stores{{3, {2, 3}}, {1, {1}}};
    }
    return record;
}

PackageRecord app(const std::string &version, uint8_t core)
{
    PackageRecord record;
    record.kind = Kind::App;
    record.system = {"windows", "", "amd64"};
    record.name = record.system.name();
    record.version = version;
    record.speaks = {core, 4, kAuxLink, 4, 2};
    return record;
}

// An index with an app and the firmware of every controller in each version.
Index indexOf(const std::vector<std::pair<std::string, uint8_t>> &versions)
{
    Index index;
    for (const auto &[version, core] : versions) {
        IndexVersion entry;
        entry.version = version;
        entry.packages.push_back({"windows-amd64", app(version, core), {}});
        for (const auto &controller : kControllers) {
            entry.packages.push_back({controller.image, firmware(controller, version, core), {}});
        }
        index.versions.push_back(entry);
    }
    return index;
}

InstalledAux installedAux(uint8_t instance, const std::string &version)
{
    InstalledAux aux;
    aux.instance = instance;
    aux.mcu = static_cast<uint16_t>(kF411.mcu);
    aux.board = static_cast<uint16_t>(kF411.board);
    aux.version = version;
    aux.image = kF411.image;
    return aux;
}

Installed installedWith(const Controller &controller, const std::string &version = kNow)
{
    Installed installed;
    installed.app = {kNow, {kCore, 4, kAuxLink, 4, 2}, {"windows", "", "amd64"}};
    InstalledMain main;
    main.mcu = static_cast<uint16_t>(controller.aux ? kS3.mcu : controller.mcu);
    main.board = static_cast<uint16_t>(controller.aux ? kS3.board : controller.board);
    main.version = version;
    main.image = controller.aux ? kS3.image : controller.image;
    main.core = kCore;
    main.layout_format = 3;
    main.instances_format = 1;
    installed.main = main;
    if (controller.aux) {
        auto aux = installedAux(5, version);
        aux.mcu = static_cast<uint16_t>(controller.mcu);
        aux.board = static_cast<uint16_t>(controller.board);
        aux.image = controller.image;
        installed.auxes.push_back(aux);
    }
    return installed;
}

Wanted wantedOf(const Controller &controller, PackageRecord record)
{
    Wanted wanted;
    if (controller.aux) {
        wanted.auxes.push_back({5, {std::move(record)}});
    } else {
        wanted.main = Candidate{std::move(record)};
    }
    return wanted;
}

std::string reasons(const Assessment &assessment)
{
    std::string text;
    for (const auto &finding : assessment.findings) {
        CHECK(finding.text.size() > 10);
        text += (text.empty() ? "" : " ") + std::string(reasonName(finding.reason));
    }
    return text;
}

// What is installed, what is wanted, and the options. A case changes one thing in them.
struct Setup
{
    Installed installed;
    Wanted wanted;
    AssessOptions options;
    Candidate &firmware() { return wanted.main ? *wanted.main : wanted.auxes.at(0).firmware; }
    InstalledController &board()
    {
        return wanted.main ? static_cast<InstalledController &>(*installed.main) : installed.auxes.at(0);
    }
};
Setup setup(const Controller &controller, const std::string &version = kNow)
{
    return {installedWith(controller), wantedOf(controller, firmware(controller, version)), {}};
}
struct Case
{
    const char *name;
    std::function<void(Setup &)> change;
    Verdict verdict;
    const char *reasons;
};
void check(Setup given, const Case &expected)
{
    CAPTURE(expected.name);
    expected.change(given);
    const auto result = assess(given.installed, given.wanted, given.options);
    CHECK(reasons(result) == expected.reasons);
    CHECK(std::string(verdictName(result.verdict)) == verdictName(expected.verdict));
}
} // namespace

TEST_CASE("update: the same checks hold for every controller")
{
    const std::vector<Case> cases{
        {"the same version again", [](Setup &) {}, Verdict::Fits, ""},
        {"another microcontroller", [](Setup &s) { s.board().mcu = 77; }, Verdict::Refused, "other_mcu"},
        {"another board", [](Setup &s) { s.board().board = 77; }, Verdict::Refused, "other_board"},
        {"several boards, one of them this", [](Setup &s) {
             auto &boards = s.firmware().record.target.boards;
             boards.insert(boards.begin(), {77, "other", ""});
         }, Verdict::Fits, ""},
        {"another microcontroller on an unknown board", [](Setup &s) { s.board().mcu = 77; s.board().board = 0; }, Verdict::Refused,
         "other_mcu"},
        {"an unknown board with the right microcontroller", [](Setup &s) { s.board().board = 0; }, Verdict::FitsWithNote,
         "confirm_board"},
        {"no override for the board", [](Setup &s) { s.board().board = 77; s.options.allow_core_mismatch = true; },
         Verdict::Refused, "other_board"},
        {"a board that says nothing", [](Setup &s) { s.board().mcu = s.board().board = 0; }, Verdict::FitsWithNote,
         "confirm_board"},
        {"another image", [](Setup &s) { s.board().image = "other"; }, Verdict::FitsWithNote, "other_image"},
        {"a file of the user", [](Setup &s) { s.firmware().local = true; }, Verdict::FitsWithNote, "local_file"},
        {"a withdrawn version", [](Setup &s) { s.firmware().withdrawn = "Motors start at full speed."; }, Verdict::Refused,
         "withdrawn"},
        {"a file that no method takes", [](Setup &s) { s.firmware().record.methods.clear(); }, Verdict::Refused, "no_method"},
    };
    for (const auto &controller : kControllers) {
        CAPTURE(controller.image);
        for (const auto &expected : cases) {
            check(setup(controller), expected);
        }
        const auto same = assess(installedWith(controller), wantedOf(controller, firmware(controller, kNow)));
        CHECK((controller.aux ? same.aux_methods.at(0) : same.main_methods) == controller.methods);

        // A main of a core version that update mode doesn't know, or none that answers, leaves only the cable.
        auto cable = controller.methods;
        std::erase_if(cable, [](Method method) { return method != Method::SerialRom && method != Method::Dfu; });
        for (const int core : {-1, kCore - 1, kCore + 1}) {
            CAPTURE(core);
            auto installed = installedWith(controller);
            if (core < 0) {
                installed.main.reset();
            } else {
                installed.main->core = static_cast<uint8_t>(core);
            }
            const auto result = assess(installed, wantedOf(controller, firmware(controller, kNow)));
            CHECK((controller.aux ? result.aux_methods.at(0) : result.main_methods) == cable);
            CHECK((result.find(Reason::CableOnly) != nullptr) == (core >= 0 && cable != controller.methods));
            CHECK(result.verdict <= Verdict::FitsWithNote);
        }
    }
}

TEST_CASE("update: the main's core version decides between an app update and a refusal")
{
    const auto newer = static_cast<uint8_t>(kCore + 1), older = static_cast<uint8_t>(kCore - 1);
    const auto index = indexOf({{"0.5.0", newer}, {"0.4.0", kCore}, {"0.3.9", kCore}, {"0.3.0", older}});
    auto withdrawn = index;
    withdrawn.versions[0].withdrawn = withdrawn.versions[1].withdrawn = "x";
    auto other_core_app = index;
    other_core_app.versions[0].packages[0].record->speaks.core = kCore;

    for (const auto *controller : {&kS3, &kH723}) {
        CAPTURE(controller->image);
        const auto result = [&](const std::string &version, uint8_t core, const Index *list, bool allow = false,
                                const char *os = "windows") {
            auto installed = installedWith(*controller, "0.3.0");
            installed.app.system.os = os;
            return assess(installed, wantedOf(*controller, firmware(*controller, version, core)), {list, allow});
        };
        const auto first = result("0.5.0", newer, &index);
        CHECK(first.verdict == Verdict::NeedsFirst);
        REQUIRE(first.find(Reason::UpdateApp));
        CHECK(first.find(Reason::UpdateApp)->version == "0.5.0");

        // No app for it: none in the list, not for this system, withdrawn, or of another core version.
        for (const auto &refused : {result("0.5.0", newer, nullptr), result("0.5.1", newer, &index),
                                    result("0.5.0", newer, &index, false, "ubuntu"), result("0.5.0", newer, &withdrawn),
                                    result("0.5.0", newer, &other_core_app)}) {
            CHECK(refused.verdict == Verdict::Refused);
            CHECK(refused.find(Reason::CoreNewer));
        }
        CHECK(result("0.5.1", newer, &index).find(Reason::CoreNewer)->version == "0.4.0");
        CHECK(result("0.5.0", newer, &withdrawn).find(Reason::CoreNewer)->version == "0.3.9");
        CHECK(result("0.5.0", newer, nullptr).find(Reason::CoreNewer)->version.empty());

        const auto old = result("0.3.0", older, &index);
        CHECK(old.verdict == Verdict::Refused);
        REQUIRE(old.find(Reason::CoreOlder));
        CHECK(old.find(Reason::CoreOlder)->version == "0.4.0");

        // The override of the CLI.
        for (const auto &allowed : {result("0.3.0", older, &index, true), result("0.5.1", newer, &index, true)}) {
            CHECK(allowed.verdict == Verdict::FitsWithNote);
            CHECK(allowed.find(Reason::CoreMismatchAllowed));
        }
    }
}

TEST_CASE("update: what only a main has")
{
    const auto index = indexOf({{kNow, kCore}});
    auto old_format = index;
    for (auto &package : old_format.versions[0].packages) {
        if (package.record->stores) {
            package.record->stores->layout = {2, {2}};
        }
    }
    const std::vector<Case> cases{
        {"a newer version", [](Setup &s) { s.firmware().record.version = kNext; }, Verdict::Fits, ""},
        {"an older version", [](Setup &s) { s.firmware().record.version = "0.3.1"; }, Verdict::FitsWithNote, "older_version"},
        {"a bare image of an unknown core version", [](Setup &s) { s.firmware().record.speaks.core.reset(); },
         Verdict::FitsWithNote, "core_unknown"},
        {"too little flash", [](Setup &s) { s.firmware().record.needs.flash_mb = 16; s.installed.main->flash_mb = 4; },
         Verdict::Refused, "too_little_flash"},
        {"enough flash", [](Setup &s) { s.firmware().record.needs.flash_mb = 4; s.installed.main->flash_mb = 16; },
         Verdict::Fits, ""},
        {"unknown flash, the same image", [](Setup &s) { s.firmware().record.needs.flash_mb = 16; }, Verdict::Fits, ""},
        {"unknown memory, another image", [](Setup &s) {
             s.firmware().record.needs = {{}, uint8_t{16}, "octal"};
             s.installed.main->image = "other";
         }, Verdict::FitsWithNote, "other_image flash_unknown psram_unknown"},
        {"the wrong PSRAM", [](Setup &s) { s.firmware().record.needs.psram = "octal"; s.installed.main->psram = "quad"; },
         Verdict::Refused, "other_psram"},
        {"no PSRAM", [](Setup &s) { s.firmware().record.needs.psram = "octal"; s.installed.main->psram = ""; },
         Verdict::Refused, "other_psram"},
        {"the right PSRAM", [](Setup &s) { s.firmware().record.needs.psram = "octal"; s.installed.main->psram = "octal"; },
         Verdict::Fits, ""},
        {"a loader that is too old", [](Setup &s) { s.firmware().record.needs.loader_boot_abi = 3; s.installed.main->loader_boot_abi = 2; },
         Verdict::NeedsFirst, "update_loader"},
        {"a loader that fits", [](Setup &s) { s.firmware().record.needs.loader_boot_abi = 3; s.installed.main->loader_boot_abi = 3; },
         Verdict::Fits, ""},
        {"an unknown loader", [](Setup &s) { s.firmware().record.needs.loader_boot_abi = 3; }, Verdict::FitsWithNote,
         "loader_unknown"},
        {"a layout that it can't read", [](Setup &s) { s.installed.main->layout_format = 4; }, Verdict::FitsWithNote,
         "settings_lost"},
        {"parameters that it can't read", [](Setup &s) { s.installed.main->instances_format = 2; }, Verdict::FitsWithNote,
         "settings_lost"},
        {"nothing saved", [](Setup &s) { s.installed.main->layout_format = 4; s.installed.main->saved_layout = false; },
         Verdict::Fits, ""},
        {"an older layout", [](Setup &s) { s.installed.main->layout_format = 2; }, Verdict::FitsWithNote, "settings_format"},
        {"the format from the index", [&old_format](Setup &s) {
             s.installed.main->layout_format.reset();
             s.options.index = &old_format;
         }, Verdict::FitsWithNote, "settings_format"},
        {"an unknown format, newer firmware", [](Setup &s) { s.installed.main->layout_format.reset(); }, Verdict::Fits, ""},
        {"an unknown format, older firmware", [](Setup &s) {
             s.installed.main->layout_format.reset();
             s.firmware().record.version = "0.3.1";
         }, Verdict::FitsWithNote, "older_version settings_unknown"},
        {"an agent of this version", [](Setup &s) { s.installed.agent = InstalledAgent{4, kCore}; }, Verdict::Fits, ""},
        {"an agent that still runs its old version", [](Setup &s) { s.installed.agent = InstalledAgent{3, kCore}; },
         Verdict::NeedsFirst, "restart_agent"},
        {"an agent of another core version", [](Setup &s) { s.installed.agent = InstalledAgent{4, kCore - 1}; },
         Verdict::NeedsFirst, "restart_agent"},
    };
    for (const auto *controller : {&kS3, &kH723}) {
        CAPTURE(controller->image);
        for (const auto &expected : cases) {
            check(setup(*controller), expected);
        }
    }
}

TEST_CASE("update: the main and its auxes are one set")
{
    const auto f411 = [](const std::string &version) { return WantedAux{5, {firmware(kF411, version)}}; };
    const std::vector<Case> cases{
        {"the main without its aux", [](Setup &s) { s.firmware().record.version = kNext; }, Verdict::NeedsFirst, "update_aux"},
        {"both", [&f411](Setup &s) { s.firmware().record.version = kNext; s.wanted.auxes = {f411(kNext)}; }, Verdict::Fits, ""},
        {"both, of different versions", [&f411](Setup &s) { s.firmware().record.version = kNext; s.wanted.auxes = {f411(kNow)}; },
         Verdict::NeedsFirst, "update_aux"},
        {"both, from different builds of one version", [&f411](Setup &s) {
             s.firmware().record.version = kNext;
             s.wanted.auxes = {f411(kMain)};
         }, Verdict::FitsWithNote, "aux_other_build"},
        {"an aux that isn't connected", [&f411](Setup &s) { s.installed.auxes.clear(); s.wanted.auxes = {f411(kNow)}; },
         Verdict::FitsWithNote, "confirm_board"},
        {"only the aux, of the main's version", [&f411](Setup &s) { s.wanted = {{}, {f411(kNow)}}; }, Verdict::Fits, ""},
        {"only the aux, of a newer version", [&f411](Setup &s) { s.wanted = {{}, {f411(kNext)}}; }, Verdict::NeedsFirst,
         "update_main"},
        {"only the aux, of an older version", [&f411](Setup &s) { s.wanted = {{}, {f411("0.3.1")}}; }, Verdict::NeedsFirst,
         "update_aux older_version"},
        {"the main alone, with the same numbers and another link version",
         [](Setup &s) { s.firmware().record.speaks.aux_link = kAuxLink + 1; }, Verdict::NeedsFirst, "update_aux"},
        {"only the aux, with another link version", [&f411](Setup &s) {
             s.wanted = {{}, {f411(kNow)}};
             s.wanted.auxes[0].firmware.record.speaks.aux_link = kAuxLink + 1;
         }, Verdict::NeedsFirst, "update_main"},
        {"a Main build over an aux that tells only its numbers", [](Setup &s) {
             s.installed.auxes[0].version = kNext;
             s.firmware().record.version = kMain;
         }, Verdict::FitsWithNote, "aux_other_build"},
        {"a Main build over an aux of the same build", [](Setup &s) {
             s.installed.auxes[0].version = kMain;
             s.installed.auxes[0].exact_version = true;
             s.firmware().record.version = kMain;
         }, Verdict::Fits, ""},
        {"two auxes, one of them wanted", [&f411](Setup &s) {
             s.installed.auxes.push_back(installedAux(6, kNow));
             s.firmware().record.version = kNext;
             s.wanted.auxes = {f411(kNext)};
         }, Verdict::NeedsFirst, "update_aux"},
    };
    const auto index = indexOf({{kNow, kCore}});
    for (const auto *controller : {&kS3, &kH723}) {
        CAPTURE(controller->image);
        for (const auto &expected : cases) {
            auto given = setup(*controller);
            given.installed.auxes = {installedAux(5, kNow)};
            given.options.index = &index;
            check(std::move(given), expected);
        }
    }
}

TEST_CASE("update: an aux is reached through the main that is installed first")
{
    const auto newer = static_cast<uint8_t>(kCore + 1), older = static_cast<uint8_t>(kCore - 1);
    const auto index = indexOf({{kNext, newer}, {kNow, kCore}});
    auto single = firmware(kF411, kNow);
    single.methods = {Method::AuxUpdate}; // as openImage() says of a single image
    const auto both = [&](std::optional<uint8_t> installed_core, uint8_t wanted_core, const PackageRecord &aux,
                          AssessOptions options) {
        auto installed = installedWith(kS3);
        installed.auxes = {installedAux(5, kNow)};
        if (installed_core) {
            installed.main->core = *installed_core;
        } else {
            installed.main.reset();
        }
        return assess(installed, {Candidate{firmware(kS3, aux.version, wanted_core)}, {{5, {aux}}}}, options);
    };
    // The main is old or silent now, and answers once it is updated.
    for (const auto core : {std::optional<uint8_t>(older), std::optional<uint8_t>()}) {
        const auto result = both(core, kCore, single, {&index, false});
        CHECK(result.aux_methods.at(0) == single.methods);
        CHECK(result.main_methods == std::vector{Method::SerialRom});
        CHECK(result.verdict == Verdict::FitsWithNote);
    }
    // With an app update first, the link works for both.
    single.version = kNext;
    const auto with_app = both(kCore, newer, single, {&index, false});
    REQUIRE(with_app.find(Reason::UpdateApp));
    CHECK(with_app.main_methods == kS3.methods);
    CHECK(with_app.aux_methods.at(0) == single.methods);
    // The override brings no app that could speak to the new main.
    const auto forced = both(newer, newer, single, {nullptr, true});
    CHECK(forced.main_methods == std::vector{Method::SerialRom});
    CHECK(forced.aux_methods.at(0).empty());
    CHECK(forced.find(Reason::NoMethod));
}

TEST_CASE("update: a main of an older core version is updated over its link, and its auxes after it")
{
    auto installed = installedWith(kS3);
    installed.main->core = kOlderCore;
    installed.auxes = {installedAux(5, kNow)};
    const Candidate main{firmware(kS3, kNext)};
    const WantedAux aux{5, {firmware(kF411, kNext)}};
    auto result = assess(installed, {main, {aux}});
    CHECK(result.main_methods == kS3.methods);
    CHECK(result.aux_methods.at(0) == kF411.methods);
    CHECK_FALSE(result.find(Reason::CableOnly));

    // Update mode has nothing for an aux.
    result = assess(installed, {{}, {aux}});
    CHECK(result.aux_methods.at(0) == std::vector{Method::Dfu});
    CHECK(result.find(Reason::CableOnly));

    // Nor does firmware that old reach its auxes, when it is installed against the advice.
    auto current = installedWith(kS3);
    current.auxes = installed.auxes;
    result = assess(current, {Candidate{firmware(kS3, "0.3.1", kOlderCore)}, {aux}}, {nullptr, true});
    CHECK(result.main_methods == kS3.methods);
    CHECK(result.aux_methods.at(0) == std::vector{Method::Dfu});

    // The agent takes no older device yet.
    installed.agent = InstalledAgent{4, kCore};
    result = assess(installed, {main, {}});
    CHECK(result.main_methods == std::vector{Method::SerialRom});
    CHECK(result.find(Reason::CableOnly));
}

TEST_CASE("update: a board that doesn't answer gets the notes about its memory")
{
    auto installed = installedWith(kS3);
    installed.main.reset();
    auto record = firmware(kS3, kNow);
    record.needs = {{}, uint8_t{16}, "octal"};
    CHECK(reasons(assess(installed, {Candidate{record}, {}})) == "confirm_board flash_unknown psram_unknown");
}

TEST_CASE("update: a candidate from an index keeps its withdrawal")
{
    auto index = indexOf({{kNow, kCore}});
    REQUIRE(candidateOf(index.versions[0], "esp32s3"));
    CHECK_FALSE(candidateOf(index.versions[0], "esp32s3")->withdrawn);
    CHECK_FALSE(candidateOf(index.versions[0], "other"));
    index.versions[0].withdrawn = "x";
    CHECK(candidateOf(index.versions[0], "esp32s3")->withdrawn == "x");
    index.versions[0].packages[1].record.reset();
    CHECK_FALSE(candidateOf(index.versions[0], "esp32s3"));
}

TEST_CASE("update: the refusals come first, then the steps in their order, then the notes")
{
    const auto newer = static_cast<uint8_t>(kCore + 1);
    const auto index = indexOf({{kNext, newer}});
    auto installed = installedWith(kH723);
    installed.agent = InstalledAgent{4, kCore};
    installed.auxes = {installedAux(6, kNow), installedAux(5, kNow)};
    installed.main->loader_boot_abi = 1;
    auto record = firmware(kH723, kNext, newer);
    record.needs.loader_boot_abi = 2;
    record.target.image = "other";
    Wanted wanted{Candidate{record, true, {}}, {}};
    const auto steps = assess(installed, wanted, {&index, false});
    CHECK(reasons(steps) == "update_app restart_agent update_loader update_aux update_aux local_file other_image");
    CHECK(steps.findings[3].aux == uint8_t{6});
    wanted.main->withdrawn = "x";
    const auto refused = assess(installed, wanted, {&index, false});
    CHECK(refused.verdict == Verdict::Refused);
    CHECK(refused.findings[0].reason == Reason::Withdrawn);

    CHECK_THROWS_AS(assess(installed, {Candidate{firmware(kF411, kNow)}, {}}), std::invalid_argument);
    CHECK_THROWS_AS(assess(installed, {{}, {{5, {firmware(kS3, kNow)}}}}), std::invalid_argument);
    CHECK_THROWS_AS(assess(installed, {Candidate{app(kNow, kCore)}, {}}), std::invalid_argument);
}

TEST_CASE("update: another version of the app")
{
    const auto verdict = [](const Installed &installed, const PackageRecord &record) {
        return reasons(assessApp(installed, {record, false, {}}));
    };
    auto installed = installedWith(kS3);
    CHECK(verdict(installed, app(kNext, kCore)).empty());
    CHECK(verdict(installed, app("0.3.1", kCore)) == "older_version");
    CHECK(verdict(installed, app(kNext, kCore + 1)) == "boards_need_update");
    installed.agent = InstalledAgent{3, kCore};
    CHECK(verdict(installed, app(kNext, kCore)) == "agent_needs_restart");
    installed.app.system = {"ubuntu", "26.04", "amd64"};
    CHECK(assessApp(installed, {app(kNext, kCore), false, {}}).verdict == Verdict::Refused);
    CHECK(assessApp(installed, {app(kNext, kCore), false, "x"}).find(Reason::Withdrawn));
    CHECK_THROWS_AS(assessApp(installed, {firmware(kS3, kNow), false, {}}), std::invalid_argument);
}

TEST_CASE("update: what a device reports becomes the installed main")
{
    drivelink::DeviceInfo info;
    info.platform.mcu_kind = 3;
    info.platform.board_id = 4;
    info.firmware_version = kNow;
    info.image = "stm32h723";
    info.protocol_version = 15;
    const auto main = installedMain(info);
    CHECK(main.mcu == 3);
    CHECK(main.board == 4);
    CHECK(main.version == kNow);
    CHECK(main.image == "stm32h723");
    CHECK(main.core == 15);
    CHECK_FALSE(main.loader_boot_abi);
}
