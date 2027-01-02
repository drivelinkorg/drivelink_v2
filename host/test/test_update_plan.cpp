// The plans of host/update (distribution/design.md, §7): one table of cases, without a device.
#include "doctest.h"

#include "drivelink/update/error.hpp"
#include "drivelink/update/method.hpp"
#include "../../protocol/test/ota_fixture.hpp"
#include "update_fixture.hpp"
#include <functional>
#include <memory>

namespace {
using namespace update_fixture;

AuxNode f411Node(uint8_t instance, const std::string &version)
{
    AuxNode node;
    node.label = "aux" + std::to_string(instance);
    node.installed.instance = instance;
    node.installed.version = version;
    if (!version.empty()) { // HELLO tells it
        node.installed.mcu = static_cast<uint16_t>(kF411.mcu);
        node.installed.board = static_cast<uint16_t>(kF411.board);
    }
    node.installed.bus = AuxBus{};
    return node;
}

Device deviceWith(const Controller &main, const std::string &version, std::vector<AuxNode> auxes = {})
{
    Device device;
    device.info.device_id = {1, 2, 3, 4, 5, 6};
    device.info.protocol_version = kCore;
    device.info.firmware_version = version;
    device.info.image = main.image;
    device.info.platform.mcu_kind = static_cast<uint8_t>(main.mcu);
    device.info.platform.board_id = static_cast<uint16_t>(main.board);
    device.auxes = std::move(auxes);
    return device;
}

std::shared_ptr<const FirmwarePackage> fileOf(const Controller &controller, const std::string &version)
{
    return std::make_shared<FirmwarePackage>(FirmwarePackage{firmware(controller, version), {}});
}

struct Setup
{
    InstalledApp app{kNow, {kCore, 4, kAuxLink, 4, 2}, {"windows", "", "amd64"}};
    Device device = deviceWith(kS3, kNow);
    Request request;
    Index index = indexOf({{kNext, kCore}, {kNow, kCore}});
    Plan plan() const { return makePlan(app, device, request, &index, methods()); }
};

// `update_aux:5 download backup install:ota install:aux_update:5`
std::string stepsOf(const Plan &plan)
{
    return wordsOf(plan.steps, [](const Step &step) {
        CHECK(step.text.size() > 10);
        return std::string(stepName(step.kind)) + (step.method ? ":" + std::string(methodName(*step.method)) : "") +
               (step.aux ? ":" + std::to_string(*step.aux) : "");
    });
}

struct Case
{
    const char *name;
    std::function<void(Setup &)> change;
    const char *steps;
    std::string version;
};

void addAux(Setup &s, const std::string &version = kNow) { s.device.auxes.push_back(f411Node(5, version)); }
void withoutAuxPackages(Setup &s)
{
    for (auto &entry : s.index.versions) {
        std::erase_if(entry.packages, [](const IndexPackage &package) { return package.record->target.aux; });
    }
}
} // namespace

TEST_CASE("update plan: the steps and their order")
{
    const std::string set = "download backup install:ota install:aux_update:5";
    const auto newer = static_cast<uint8_t>(kCore + 1);
    const std::vector<Case> cases{
        {"the newest version", [](Setup &) {}, "download backup install:ota", kNext},
        {"a named version", [](Setup &s) { s.request.version = kNow; s.device.info.firmware_version = kNext; },
         "download backup install:ota", kNow},
        {"a device that is newer than the list", [](Setup &s) { s.device.info.firmware_version = "0.3.9"; }, "", ""},
        {"the same, and its version is withdrawn", [](Setup &s) {
             s.device.info.firmware_version = kNext;
             s.index.versions[0].withdrawn = "x";
         }, "download backup install:ota", kNow},
        {"without a backup", [](Setup &s) { s.request.backup = false; }, "download install:ota", kNext},
        {"installed already", [](Setup &s) { s.device.info.firmware_version = kNext; }, "", kNext},
        {"installed already, once more", [](Setup &s) { s.device.info.firmware_version = kNext; s.request.reinstall = true; },
         "download backup install:ota", kNext},
        {"the main and its aux", [](Setup &s) { addAux(s); }, set.c_str(), kNext},
        {"two auxes", [](Setup &s) { addAux(s); s.device.auxes.push_back(f411Node(6, kNow)); },
         "download backup install:ota install:aux_update:5 install:aux_update:6", kNext},
        {"the aux has it, the main not", [](Setup &s) { addAux(s, kNext); }, "download backup install:ota", kNext},
        {"the main has it, the aux not", [](Setup &s) { addAux(s); s.device.info.firmware_version = kNext; },
         "download backup install:aux_update:5", kNext},
        {"an aux that waits in its bootloader", [](Setup &s) {
             addAux(s, kNext);
             s.device.auxes[0].bootloader = true;
             s.device.info.firmware_version = kNext;
         }, "download backup install:aux_update:5", kNext},
        {"a Main build, which an aux doesn't name", [](Setup &s) {
             s.index = indexOf({{kMain, kCore}});
             addAux(s, kNext);
         }, set.c_str(), kMain},
        {"an aux without firmware in the version", [](Setup &s) { addAux(s); withoutAuxPackages(s); },
         "update_aux:5 download backup install:ota", kNext},
        {"the same, when its version fits", [](Setup &s) { addAux(s, kNext); withoutAuxPackages(s); },
         "download backup install:ota", kNext},
        {"the same, and the user leaves the auxes", [](Setup &s) { addAux(s); withoutAuxPackages(s); s.request.main_only = true; },
         "download backup install:ota", kNext},
        {"the same, with a file for the aux", [](Setup &s) {
             addAux(s);
             withoutAuxPackages(s);
             s.request.aux_files[5] = fileOf(kF411, kNext);
         }, set.c_str(), kNext},
        {"an aux that doesn't answer", [](Setup &s) { addAux(s, ""); }, "update_aux:5 download backup install:ota", kNext},
        {"the same, with a file for it", [](Setup &s) { addAux(s, ""); s.request.aux_files[5] = fileOf(kF411, kNext); },
         "update_aux:5 download backup install:ota install:aux_update:5", kNext},
        {"a file for an aux on another bus", [](Setup &s) {
             addAux(s);
             s.device.auxes[0].installed.bus = AuxBus{true, 400'000};
             s.request.aux_files[5] = fileOf(kF411, kNext);
         }, "", kNext},
        {"a file for an aux whose bus isn't known", [](Setup &s) {
             addAux(s);
             s.device.auxes[0].installed.bus.reset();
             s.request.aux_files[5] = fileOf(kF411, kNext);
         }, set.c_str(), kNext},
        {"an aux on a bus that isn't known", [](Setup &s) { addAux(s); s.device.auxes[0].installed.bus.reset(); },
         "update_aux:5 download backup install:ota", kNext},
        {"an aux on I2C, and firmware for SPI", [](Setup &s) { addAux(s); s.device.auxes[0].installed.bus = AuxBus{true, 400'000}; },
         "update_aux:5 download backup install:ota", kNext},
        {"an aux that only a cable reaches", [](Setup &s) {
             addAux(s);
             s.device.auxes[0].installed.mcu = static_cast<uint16_t>(kControllers[3].mcu);
             s.device.auxes[0].installed.board = static_cast<uint16_t>(kControllers[3].board);
         }, "use_cable:5 download backup install:ota", kNext},
        {"a file for the main", [](Setup &s) { s.request.main_file = fileOf(kS3, kNext); }, "backup install:ota", ""},
        {"files for both", [](Setup &s) {
             addAux(s);
             s.request.main_file = fileOf(kS3, kNext);
             s.request.aux_files[5] = fileOf(kF411, kNext);
         }, "backup install:ota install:aux_update:5", ""},
        {"a file for the main alone", [](Setup &s) { addAux(s); s.request.main_file = fileOf(kS3, kNext); },
         "update_aux:5 backup install:ota", ""},
        {"files alone: an aux, and nothing for the main", [](Setup &s) {
             addAux(s);
             s.request.files_only = true;
             s.request.aux_files[5] = fileOf(kF411, kNow);
         }, "backup install:aux_update:5", ""},
        {"files alone: the main", [](Setup &s) { s.request.files_only = true; s.request.main_file = fileOf(kS3, kNext); },
         "backup install:ota", ""},
        {"files alone: both", [](Setup &s) {
             addAux(s);
             s.request.files_only = true;
             s.request.main_file = fileOf(kS3, kNext);
             s.request.aux_files[5] = fileOf(kF411, kNext);
         }, "backup install:ota install:aux_update:5", ""},
        {"files alone: none chosen", [](Setup &s) { s.request.files_only = true; }, "", ""},
        {"a latched fault", [](Setup &s) { s.device.fault = true; }, "download backup install:ota", kNext},
        {"an older device", [](Setup &s) {
             s.device.info.update_only = true;
             s.device.info.protocol_version = kOlderCore;
         }, "download install:ota", kNext},
        {"an agent that still runs its old version", [](Setup &s) { s.device.agent = InstalledAgent{3, kCore}; },
         "restart_agent download backup install:ota", kNext},
        {"the newest needs another DriveLink", [newer](Setup &s) { s.index = indexOf({{"0.5.0", newer}, {kNext, kCore}}); },
         "download backup install:ota", kNext},
        {"every version needs another DriveLink", [newer](Setup &s) { s.index = indexOf({{"0.5.0", newer}}); },
         "update_app download backup install:ota", "0.5.0"},
        {"the newest is withdrawn", [](Setup &s) {
             s.index = indexOf({{"0.3.4", kCore}, {kNext, kCore}});
             s.index.versions[0].withdrawn = "x";
         }, "download backup install:ota", kNext},
        {"a withdrawn version by its name", [](Setup &s) {
             s.index.versions[0].withdrawn = "x";
             s.request.version = kNext;
         }, "", kNext},
        {"another image of the board", [](Setup &s) { s.device.info.image = "esp32s3-r8-xip"; }, "download backup install:ota", kNext},
        {"recover an aux", [](Setup &s) { addAux(s, ""); s.request.recover = 5; },
         "download backup install:aux_recover:5 install:aux_update:5", kNow},
        {"recover one that answers and has the version", [](Setup &s) { addAux(s); s.request.recover = 5; },
         "download backup install:aux_recover:5 install:aux_update:5", kNow},
        {"recover with a file", [](Setup &s) { addAux(s, ""); s.request.recover = 5; s.request.aux_files[5] = fileOf(kF411, kNow); },
         "backup install:aux_recover:5 install:aux_update:5", ""},
        {"recover with a bootloader alone, which has a version of its own", [](Setup &s) {
             addAux(s, "");
             auto boot = firmware(kF411, "0.1.0");
             boot.methods = {Method::AuxRecover};
             s.request.recover = 5;
             s.request.aux_files[5] = std::make_shared<FirmwarePackage>(FirmwarePackage{boot, {}});
         }, "backup install:aux_recover:5", ""},
    };
    for (const auto &expected : cases) {
        CAPTURE(expected.name);
        Setup given;
        expected.change(given);
        const auto plan = given.plan();
        CHECK(stepsOf(plan) == expected.steps);
        CHECK(plan.version == expected.version);
        CHECK(plan.device == given.device.info.device_id);
    }
}

TEST_CASE("update plan: what it says to the user")
{
    SUBCASE("a refused plan has no step, and the reason")
    {
        Setup s;
        s.index.versions[0].withdrawn = "Motors start at full speed.";
        s.request.version = kNext;
        const auto plan = s.plan();
        CHECK(plan.refused());
        CHECK_FALSE(plan.upToDate());
        CHECK(plan.assessment.find(Reason::Withdrawn));
    }
    SUBCASE("a current device")
    {
        Setup s;
        s.device.info.firmware_version = kNext;
        CHECK(s.plan().upToDate());
        // An aux that no package fits blocks ARM, so it is named.
        addAux(s);
        withoutAuxPackages(s);
        const auto plan = s.plan();
        CHECK(plan.upToDate());
        REQUIRE(plan.notes.size() == 1);
        CHECK(plan.notes[0].contains("ARM is blocked"));
    }
    SUBCASE("a device that is newer than the list stays as it is")
    {
        Setup s;
        s.device.info.firmware_version = "0.3.9";
        const auto plan = s.plan();
        CHECK(plan.upToDate());
        REQUIRE(plan.notes.size() == 1);
        CHECK(plan.notes[0].contains("Name a version"));
    }
    SUBCASE("a file for another bus or clock")
    {
        Setup s;
        addAux(s);
        s.device.auxes[0].installed.bus = AuxBus{true, 100'000};
        s.request.aux_files[5] = fileOf(kF411, kNext);
        const auto plan = s.plan();
        CHECK(plan.refused());
        REQUIRE(plan.assessment.find(Reason::OtherBus));
        CHECK(plan.assessment.find(Reason::OtherBus)->text.contains("I2C with 100 kHz"));
        CHECK(fitsBus({true, 100'000}, {true, 100'000}));
        CHECK(fitsBus({true, 100'000}, {true, 0}));
        CHECK_FALSE(fitsBus({true, 100'000}, {true, 400'000}));
        CHECK_FALSE(fitsBus({}, {true, 0}));
    }
    SUBCASE("unsaved changes are lost at the restart")
    {
        Setup s;
        s.device.unsaved = true;
        REQUIRE(s.plan().notes.size() == 1);
        CHECK(s.plan().notes[0].contains("the backup has them"));
        s.request.backup = false;
        CHECK_FALSE(s.plan().notes.at(0).contains("the backup has them"));
    }
    SUBCASE("an older device shows no auxes and has no backup")
    {
        Setup s;
        s.device.info.update_only = true;
        s.device.info.protocol_version = kOlderCore;
        const auto plan = s.plan();
        CHECK_FALSE(plan.backup);
        CHECK(plan.notes.size() == 2);
    }
    SUBCASE("only an aux's steps erase something")
    {
        Setup s;
        addAux(s);
        for (const auto &step : s.plan().steps) {
            CHECK(step.erases.empty() == (step.kind != StepKind::Install || !step.aux));
        }
    }
    SUBCASE("a latched fault")
    {
        Setup s;
        s.device.fault = true;
        REQUIRE(s.plan().notes.size() == 1);
        CHECK(s.plan().notes[0].contains("fault is latched"));
        s.device.info.firmware_version = kNext; // nothing to install, so nothing to say
        CHECK(s.plan().notes.empty());
    }
    SUBCASE("a file of the build that runs")
    {
        Setup s;
        const auto image = drivelink::describeOtaImage(otaFixture());
        auto record = firmware(kS3, kNow);
        record.files = {{"app.bin", "app", 0x10000, uint32_t(image.bytes.size()), image.sha256}};
        s.request.files_only = true;
        s.request.main_file = std::make_shared<const FirmwarePackage>(FirmwarePackage{record, {{"app.bin", image.bytes}}});
        CHECK(s.plan().notes.empty());
        s.device.info.build_id = image.buildId();
        REQUIRE(s.plan().notes.size() == 1);
        CHECK(s.plan().notes[0].contains("runs this build already"));
    }
    SUBCASE("files of the user in the wrong place")
    {
        Setup s;
        addAux(s);
        s.request.main_file = fileOf(kF411, kNext);
        CHECK(outcome([&] { s.plan(); }) == "refused");
        s.request.main_file.reset();
        s.request.files_only = true;
        s.request.aux_files[5] = fileOf(kS3, kNext);
        CHECK(outcome([&] { s.plan(); }) == "refused");
        s.request.aux_files[5] = std::make_shared<const FirmwarePackage>(FirmwarePackage{app(kNext, kCore), {}});
        CHECK(outcome([&] { s.plan(); }) == "refused");
    }
    SUBCASE("files of the user")
    {
        Setup s;
        CHECK_FALSE(s.plan().usesFiles());
        s.request.main_file = fileOf(kS3, kNext);
        CHECK(makePlan(s.app, s.device, s.request, nullptr, methods()).usesFiles());
    }
    SUBCASE("a reset of the auxes that the user leaves is a note")
    {
        Setup s;
        addAux(s);
        s.request.main_only = true;
        const auto plan = s.plan();
        CHECK(plan.usersStep() == nullptr);
        REQUIRE(plan.assessment.find(Reason::UpdateAux));
        CHECK(plan.assessment.find(Reason::UpdateAux)->level == Verdict::FitsWithNote);
    }
}

TEST_CASE("update plan: an agent of another version")
{
    const Setup s;
    const auto restart = planForAgent(s.app, {3, kCore});
    CHECK(stepsOf(restart) == "restart_agent");
    CHECK(restart.steps[0].command == "sudo systemctl restart drivelink-agent");
    CHECK(restart.steps[0].text.contains("disarms every device"));
    CHECK(restart.usersStep() == &restart.steps[0]);
    for (const auto &agent : {InstalledAgent{5, kCore}, InstalledAgent{4, kCore + 1}}) {
        const auto update = planForAgent(s.app, agent);
        CHECK(stepsOf(update) == "update_app");
        CHECK(update.assessment.find(Reason::UpdateApp));
    }

    drivelink::Error refused(drivelink::ErrorKind::Rejected, "agent refused the connection");
    CHECK_FALSE(refusingAgent(refused));
    refused.agent_version = 3;
    refused.agent_core = kCore;
    REQUIRE(refusingAgent(refused));
    CHECK(refusingAgent(refused)->agent == 3);
    CHECK(refusingAgent(refused)->core == kCore);
}

TEST_CASE("update plan: nothing that fits what was asked")
{
    const std::vector<std::pair<const char *, std::function<void(Setup &)>>> cases{
        {"an empty list", [](Setup &s) { s.index.versions.clear(); }},
        {"every version is withdrawn", [](Setup &s) {
             for (auto &entry : s.index.versions) {
                 entry.withdrawn = "x";
             }
         }},
        {"a version that isn't in the list", [](Setup &s) { s.request.version = "9.9.9"; }},
        {"no firmware for the board", [](Setup &s) { s.device.info.image.clear(); s.device.info.platform.board_id = 77; }},
        {"recover, and the main's version isn't in the list", [](Setup &s) {
             addAux(s, "");
             s.device.info.firmware_version = "0.2.0";
             s.request.recover = 5;
         }},
        {"recover, and only SPI firmware for I2C", [](Setup &s) {
             addAux(s, "");
             s.device.auxes[0].installed.bus = AuxBus{true, 100'000};
             s.request.recover = 5;
         }},
    };
    for (const auto &[name, change] : cases) {
        CAPTURE(name);
        Setup s;
        change(s);
        const auto code = [&] {
            try {
                (void)s.plan();
            } catch (const UpdateError &error) {
                return std::string(codeName(error.code));
            }
            return std::string("none");
        }();
        CHECK(code == "no_version");
    }
}

TEST_CASE("update plan: an aux by its name")
{
    const auto device = deviceWith(kS3, kNow, {f411Node(5, kNow), f411Node(6, kNow)});
    REQUIRE(device.aux("aux6"));
    CHECK(device.aux("aux6")->installed.instance == 6);
    CHECK(device.aux("72:5") == device.aux(uint8_t{5}));
    CHECK(device.aux("aux7") == nullptr);
    CHECK(device.aux(uint8_t{7}) == nullptr);
}

TEST_CASE("update plan: downloads for no device")
{
    auto index = indexOf({{kNext, kCore}, {kNow, kCore}});
    const auto two = planDownload(index, "", {"esp32s3", "f411_spi"});
    CHECK(two.version == kNext);
    CHECK(two.items.size() == 2);
    CHECK(stepsOf(two) == "download");
    index.versions[0].withdrawn = "x";
    CHECK(planDownload(index, "", {"esp32s3"}).version == kNow);
    CHECK_THROWS_AS(planDownload(index, "", {"windows-amd64"}), UpdateError);
    CHECK_THROWS_AS(planDownload(index, "9.9.9", {"esp32s3"}), UpdateError);
    index.versions.clear();
    CHECK_THROWS_AS(planDownload(index, "", {"esp32s3"}), UpdateError);
}
