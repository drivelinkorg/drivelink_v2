// Boards on a cable, without a link: their plans, what is kept of an installation that was cut, what is read from their
// flash, and the port. The CLI's cases with a fake loader are in cable_cli_integration.py.
#include "doctest.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <functional>

#include "board_port.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/kept_plan.hpp"
#include "drivelink/update/method.hpp"
#include "files.hpp"
#include "serial_rom.hpp"
#include "update_fixture.hpp"

namespace {
using namespace update_fixture;
namespace fs = std::filesystem;
const Controller &kS3Aux = kControllers[3];
const std::string kPort = "serial://COM9", kMac = "348518ac12f0";

struct Setup
{
    InstalledApp app{kNow, {kCore, 4, kAuxLink, 4, 2}, {"windows", "", "amd64"}};
    std::string port = kPort;
    FoundBoard board{.port = kPort, .text = "An ESP32-S3", .id = kMac};
    bool looked = true;
    Request request;
    std::optional<KeptPlan> kept;
    Index index = indexOf({{kNext, kCore}, {kNow, kCore}});

    Setup()
    {
        board.installed.mcu = static_cast<uint16_t>(kS3.mcu);
        board.installed.flash_mb = uint8_t{16};
        board.installed.psram = "";
        board.installed.saved_layout = false;
    }
    void has(const Controller &controller, const std::string &version)
    {
        board.installed.board = static_cast<uint16_t>(controller.board);
        board.installed.image = controller.image;
        board.installed.version = version;
        board.installed.saved_layout = board.aux = controller.aux;
        board.installed.saved_layout = !controller.aux;
    }
    // An STM32 in its USB loader, with this version of its image or blank.
    void inDfu(const Controller &controller, const std::string &version)
    {
        port = "dfu://348518AC12F0";
        board = {.method = Method::Dfu, .port = port, .text = "An STM32", .id = kMac};
        board.installed.mcu = static_cast<uint16_t>(controller.mcu);
        if (!version.empty()) {
            has(controller, version);
        }
    }
    PackageRecord &record(size_t version, const Controller &controller)
    {
        for (auto &package : index.versions.at(version).packages) {
            if (package.name == controller.image) {
                return *package.record;
            }
        }
        throw std::logic_error("no such package");
    }
    Plan plan() const { return planBoard(app, port, looked ? &board : nullptr, request, &index, kept ? &*kept : nullptr, methods()); }
};

// `esp32s3 0.3.3: look download serial_rom`, with `erase` for a full erase.
std::string told(const Plan &plan)
{
    std::string text = plan.items.empty() ? "?" : plan.items[0].firmware.record.target.image + " " + plan.items[0].firmware.record.version;
    text += plan.refused() ? " refused" : "";
    text += !plan.items.empty() && plan.items[0].erase_all ? " erase" : "";
    return text + ": " + wordsOf(plan.steps, [](const Step &step) {
               CHECK(step.text.ends_with('.'));
               return std::string(step.method ? methodName(*step.method) : stepName(step.kind));
           });
}

struct Case
{
    const char *name;
    std::function<void(Setup &)> change;
    std::string expected;
    std::string note; // part of one
};
void checkPlans(const std::vector<Case> &cases)
{
    for (const auto &test : cases) {
        CAPTURE(test.name);
        Setup setup;
        test.change(setup);
        const auto plan = setup.plan();
        CHECK(told(plan) == test.expected);
        CHECK(plan.port == setup.port);
        CHECK(plan.usersStep() == nullptr);
        if (!plan.items.empty()) {
            CHECK(plan.items[0].board == (setup.looked && !setup.board.needs_driver ? kMac : ""));
        }
        CHECK((test.note.empty() || std::ranges::any_of(plan.notes, [&](const auto &note) { return note.contains(test.note); })));
    }
}
} // namespace

TEST_CASE("update cable: the plan for a board without a link")
{
    const KeptPlan cut{kMac, "esp32s3", kNow, false, false};
    const std::vector<Case> cases{
        {"blank", [](Setup &) {}, "esp32s3 0.3.3: download serial_rom", "An aux needs its own"},
        {"not looked at yet", [](Setup &s) { s.looked = false; }, "?: look serial_rom", ""},
        {"not looked at yet, with an image", [](Setup &s) { s.looked = false; s.request.image = "s3aux_spi"; },
         "s3aux_spi 0.3.3: look download serial_rom", "version of its main"},
        {"the image that it has", [](Setup &s) { s.has(kS3Aux, kNow); }, "s3aux_spi 0.3.3: download serial_rom", "version of its main"},
        {"an aux with a version", [](Setup &s) { s.has(kS3Aux, kNow); s.request.version = kNow; }, "s3aux_spi 0.3.2: download serial_rom", ""},
        {"a main becomes an aux", [](Setup &s) { s.has(kS3, kNow); s.request.image = "s3aux_spi"; },
         "s3aux_spi 0.3.3: download serial_rom", ""},
        {"the version that it has", [](Setup &s) { s.has(kS3, kNext); }, "esp32s3 0.3.3: download serial_rom", ""},
        {"a full erase", [](Setup &s) { s.has(kS3, kNow); s.request.erase_all = true; }, "esp32s3 0.3.3 erase: download serial_rom", ""},
        {"the newest that this program can operate",
         [](Setup &s) { s.record(0, kS3).speaks.core = static_cast<uint8_t>(kCore + 1); }, "esp32s3 0.3.2: download serial_rom", ""},
        {"a withdrawn version", [](Setup &s) { s.index.versions[0].withdrawn = "It is bad."; }, "esp32s3 0.3.2: download serial_rom", ""},
        {"too little flash", [](Setup &s) { s.board.installed.flash_mb = uint8_t{4}; s.request.image = "s3aux_spi";
                                            s.record(0, kS3Aux).needs.flash_mb = uint8_t{16}; s.record(1, kS3Aux).needs.flash_mb = uint8_t{16}; },
         "s3aux_spi 0.3.3 refused: ", ""},
        {"no PSRAM", [](Setup &s) { s.record(0, kS3).needs.psram = "octal"; s.record(1, kS3).needs.psram = "octal"; },
         "esp32s3 0.3.3 refused: ", ""},
        {"a cut installation", [&](Setup &s) { s.kept = cut; }, "esp32s3 0.3.2: download serial_rom", "This completes it"},
        {"a cut one with a full erase", [&](Setup &s) { s.kept = cut; s.kept->erase_all = true; }, "esp32s3 0.3.2: download serial_rom",
         "Ask for the full erase again"},
        {"a cut one with a full erase, asked for again",
         [&](Setup &s) { s.kept = cut; s.kept->erase_all = s.request.erase_all = true; }, "esp32s3 0.3.2 erase: download serial_rom", "This completes it"},
        {"a cut one whose version is gone", [&](Setup &s) { s.kept = cut; s.kept->version = "0.3.1"; }, "esp32s3 0.3.3: download serial_rom",
         "no longer"},
        {"the user's choice counts more", [&](Setup &s) { s.kept = cut; s.request.version = kNext; }, "esp32s3 0.3.3: download serial_rom", ""},
    };
    checkPlans(cases);
}

TEST_CASE("update cable: the plan for an STM32 in its USB loader")
{
    const std::vector<Case> cases{
        {"an H723 with its image", [](Setup &s) { s.inDfu(kH723, kNow); }, "stm32h723 0.3.3: download dfu", ""},
        {"an aux with its image", [](Setup &s) { s.inDfu(kF411, kNow); }, "f411_spi 0.3.3: download dfu", "version of its main"},
        {"a blank one with a named image", [](Setup &s) { s.inDfu(kH723, ""); s.request.image = "stm32h723"; }, "stm32h723 0.3.3: download dfu", ""},
        {"one that isn't there yet", [](Setup &s) { s.inDfu(kH723, ""); s.looked = false; }, "?: look dfu", ""},
        {"one that isn't there yet, with an image", [](Setup &s) { s.inDfu(kH723, ""); s.looked = false; s.request.image = "stm32h723"; },
         "stm32h723 0.3.3: look download dfu", ""},
        {"one without a driver", [](Setup &s) { s.inDfu(kH723, ""); s.board.needs_driver = true; }, "?: driver look dfu", ""},
        {"one without a driver, with an image", [](Setup &s) { s.inDfu(kH723, ""); s.board.needs_driver = true; s.request.image = "stm32h723"; },
         "stm32h723 0.3.3: driver look download dfu", ""},
        {"firmware for another chip", [](Setup &s) { s.inDfu(kF411, ""); s.request.image = "stm32h723"; }, "stm32h723 0.3.3 refused: ", ""},
        {"firmware for an ESP32-S3", [](Setup &s) { s.inDfu(kH723, kNow); s.request.image = "esp32s3"; }, "esp32s3 0.3.3 refused: ", ""},
        {"a cut installation on a blank board", [](Setup &s) { s.inDfu(kH723, ""); s.kept = KeptPlan{kMac, "stm32h723", kNow, false, false}; },
         "stm32h723 0.3.2: download dfu", "This completes it"},
    };
    checkPlans(cases);
    // The same F411 with its aux on the other bus is another board: only a file whose image is named makes it one (distribution/D-DU7b-7).
    const Controller other_bus{"f411_i2c", true, McuKind::Stm32f411, BoardId::WeactBlackpillF411AuxI2c, {Method::Dfu}};
    Setup bus;
    bus.inDfu(kF411, kNow);
    bus.request.main_file = std::make_shared<const FirmwarePackage>(FirmwarePackage{firmware(other_bus, kNext), {}});
    CHECK(told(bus.plan()) == "f411_i2c 0.3.3 refused: ");
    bus.request.image = "f411_i2c";
    CHECK(told(bus.plan()) == "f411_i2c 0.3.3: dfu");
    bus.request.image = "f411_spi";
    CHECK(outcome([&] { (void)bus.plan(); }) == "refused");
    bus.request.image = "f411_i2c";
    bus.inDfu(kH723, kNow); // the name doesn't make another chip of it
    CHECK(told(bus.plan()) == "f411_i2c 0.3.3 refused: ");
    // A blank STM32 doesn't say which board it is, so the message names the images for its chip.
    for (const auto *controller : {&kH723, &kF411}) {
        Setup setup;
        setup.inDfu(*controller, "");
        std::string message;
        try {
            (void)setup.plan();
        } catch (const UpdateError &error) {
            CHECK(error.code == Code::NoVersion);
            message = error.what();
        }
        CHECK(message.ends_with(std::string(": ") + controller->image));
        for (auto &entry : setup.index.versions) {
            std::erase_if(entry.packages, [&](const IndexPackage &package) { return package.name == controller->image; });
        }
        CHECK(outcome([&] { (void)setup.plan(); }) == "no_version");
    }
}

TEST_CASE("update cable: what has no plan for a board")
{
    Setup setup;
    setup.request.image = "esp32s4";
    CHECK(outcome([&] { (void)setup.plan(); }) == "no_version");
    setup.request.version = kNext;
    CHECK(outcome([&] { (void)setup.plan(); }) == "no_version");
    setup = {};
    setup.request.version = "9.9.9";
    CHECK(outcome([&] { (void)setup.plan(); }) == "no_version");
    setup = {};
    setup.kept = KeptPlan{kMac, "esp32s3", kNext, true, false};
    CHECK(outcome([&] { (void)setup.plan(); }) == "no_version");
    setup = {};
    setup.inDfu(kH723, "");
    setup.request.erase_all = true;
    CHECK_THROWS_AS((void)setup.plan(), std::invalid_argument);
    // A method that can't work at this port is the user's step.
    setup = {};
    const auto plan = planBoard(setup.app, "tcp://127.0.0.1:1", &setup.board, {}, &setup.index, nullptr, methods());
    REQUIRE(plan.usersStep());
    CHECK(plan.usersStep()->kind == StepKind::UseCable);
}

TEST_CASE("update cable: what is kept of an installation that was cut")
{
    const auto folder = fs::temp_directory_path() / ("drivelink-kept-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const KeptPlans plans(folder);
    CHECK_FALSE(plans.find(kMac));
    const KeptPlan plan{kMac, "s3aux_spi", kNext, true, true};
    plans.keep(plan);
    CHECK(plans.find(kMac) == plan);
    CHECK_FALSE(plans.find("348518ac12f1"));

    const auto file = folder / (kMac + ".json");
    const auto good = readText(file, 1000).value();
    writeText(folder / "348518ac12f1.json", good); // of another board
    CHECK_FALSE(plans.find("348518ac12f1"));
    for (const std::string damaged : {"", "{", "[]", "{}", R"({"board":1})", R"({"board":"348518ac12f0","image":"","version":"","from_file":false,"erase_all":false})"}) {
        CAPTURE(damaged);
        writeText(file, damaged);
        CHECK_FALSE(plans.find(kMac));
    }
    writeText(file, std::string(5000, ' ') + good);
    CHECK_FALSE(plans.find(kMac));
    plans.keep(plan);
    plans.drop(kMac);
    CHECK_FALSE(plans.find(kMac));
    plans.drop("../outside");
    CHECK_FALSE(plans.find("../outside"));
    CHECK(outcome([&] { plans.keep({"../outside", "a", "b", false, false}); }) == "storage");
    fs::remove_all(folder);

    CHECK(boardId("34:85:18:AC:12:F0") == kMac);
    CHECK(boardId("34-85-18-ac-12-f0") == kMac);
    for (const auto *const wrong : {"", "34:85:18:AC:12", "34:85:18:AC:12:F0:00", "COM3", "34 85 18 ac 12 f0"}) {
        CHECK(boardId(wrong).empty());
    }
}

TEST_CASE("update cable: the image that a board has is found in its flash")
{
    FileBytes flash(0x400000, 0xFF);
    const auto put = [&flash](size_t at, std::initializer_list<uint8_t> bytes) { std::ranges::copy(bytes, flash.begin() + static_cast<std::ptrdiff_t>(at)); };
    const auto app = [&](size_t at, uint8_t board, const std::string &image, const std::string &version) {
        std::fill_n(flash.begin() + static_cast<std::ptrdiff_t>(at), 1024, uint8_t{0});
        put(at, {0xE9});
        put(at + 288, {'D', 'L', 'A', 'P', 'P', 0, '\r', '\n', 2, static_cast<uint8_t>(kS3.mcu), board, 0});
        std::ranges::copy(version, flash.begin() + static_cast<std::ptrdiff_t>(at + 304));
        std::fill_n(flash.begin() + static_cast<std::ptrdiff_t>(at + 336), 40, uint8_t{7});
        std::ranges::copy(image, flash.begin() + static_cast<std::ptrdiff_t>(at + 376));
    };
    const auto found = [&flash] {
        const auto image = findInstalledImage([&flash](uint32_t address, uint32_t size) {
            REQUIRE(uint64_t{address} + size <= flash.size());
            return FileBytes(flash.begin() + address, flash.begin() + address + size);
        });
        return image ? image->image + " " + image->version : "nothing";
    };
    CHECK(found() == "nothing"); // blank
    put(0x8000, {0xAA, 0x50, 1, 0, 0, 0xF0, 0, 0, 0, 0x20, 0, 0});             // the choice of the slot
    put(0x8020, {0xAA, 0x50, 0, 0x10, 0, 0, 2, 0, 0, 0, 0x1F, 0});             // the first slot at 0x20000
    put(0x8040, {0xAA, 0x50, 0, 0x11, 0, 0, 0x21, 0, 0, 0, 0x1F, 0});          // the second at 0x210000
    CHECK(found() == "nothing"); // a table without apps
    const auto main = static_cast<uint8_t>(kS3.board);
    app(0x210000, main, "esp32s3", kNow);
    CHECK(found() == "esp32s3 " + kNow); // the only one
    app(0x20000, main, "esp32s3-r8-xip", kNext);
    CHECK(found() == "esp32s3-r8-xip " + kNext); // the first slot, when nothing is chosen
    const auto choose = [&put](size_t at, std::array<uint8_t, 8> counter_and_crc, uint8_t state) {
        const auto &c = counter_and_crc;
        put(at, {c[0], c[1], c[2], c[3]});
        put(at + 24, {state, 0, 0, 0, c[4], c[5], c[6], c[7]});
    };
    constexpr uint8_t kValid = 2, kInvalid = 3, kAborted = 4;
    constexpr std::array<uint8_t, 8> kSecond{2, 0, 0, 0, 0x74, 0x37, 0xF6, 0x55}, kThird{3, 0, 0, 0, 0x11, 0x50, 0x4A, 0xED};
    choose(0xF000, kSecond, kValid);
    CHECK(found() == "esp32s3 " + kNow);
    choose(0x10000, kThird, kValid);
    CHECK(found() == "esp32s3-r8-xip " + kNext);
    for (const auto given_up : {kInvalid, kAborted}) { // the device went back to the other one
        choose(0x10000, kThird, given_up);
        CHECK(found() == "esp32s3 " + kNow);
    }
    choose(0x10000, {3, 0, 0, 0, 1, 2, 3, 4}, kValid); // it was cut
    CHECK(found() == "esp32s3 " + kNow);
    choose(0x10000, kThird, kValid);
    flash[0x20000] = 0xFF; // it was cut, so the other one starts
    CHECK(found() == "esp32s3 " + kNow);
    app(0x210000, 0xEE, "esp32s3", kNow); // for a board that nobody knows
    CHECK(found() == "nothing");
}

TEST_CASE("update cable: a port that isn't there fails at once")
{
    const auto start = std::chrono::steady_clock::now();
    for (const auto *const wrong : {"serial://DRIVELINK-NO-SUCH-PORT", "tcp://127.0.0.1:1", "tcp://nowhere", "tcp://127.0.0.1:0", "tcp://127.0.0.1:99999",
                                    "tcp://127.0.0.1", "COM3", ""}) {
        CAPTURE(wrong);
        CHECK(outcome([&] { (void)openBoardPort(wrong); }) == "port");
    }
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(20));
    CHECK(methodOf(methods(), Method::SerialRom)->takes("serial://COM3"));
    CHECK_FALSE(methodOf(methods(), Method::SerialRom)->takes("tcp://127.0.0.1:1"));
}
