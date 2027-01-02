// What every install method of host/update keeps to, the backup files, and a method that only a test has.
#include "doctest.h"

#include "drivelink/update/backup.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/method.hpp"
#include "../../protocol/test/ota_fixture.hpp"
#include "files.hpp"
#include "update_fixture.hpp"
#include <array>
#include <fstream>
#include <memory>

namespace {
using namespace update_fixture;
namespace fs = std::filesystem;

// Stands for a cable method that needs no port of this computer.
class Cable final : public UpdateMethod
{
  public:
    Method id() const override { return Method::SerialRom; }
    std::vector<FoundBoard> find() const override { return {{Method::SerialRom, "COM9", "An ESP32-S3 in its ROM loader"}}; }
    Step plan(const Item &item) const override { return {.text = "Install " + item.firmware.record.version + " over the cable."}; }
    std::string run(const Job &job) const override
    {
        if (!job.firmware.file("app")) {
            throw UpdateError(Code::Package, "no app");
        }
        throw drivelink::Error(drivelink::ErrorKind::Connection, "no board on " + job.link.endpoint);
    }
    std::string afterFailure(const Item &) const override { return "Put the board in its loader and install again."; }
};

const Controller &controllerOf(Method method)
{
    return method == Method::AuxUpdate || method == Method::AuxRecover ? kF411 : method == Method::Dfu ? kH723 : kS3;
}

Item itemFor(Method method)
{
    const auto &controller = controllerOf(method);
    Item item{{}, "", Candidate{firmware(controller, kNext)}, {}, nullptr};
    if (controller.aux) {
        item.aux = uint8_t{5};
        item.label = "arm";
    }
    return item;
}

// An aux's file, with its app descriptor.
FileBytes imageFor(const Controller &controller, const std::string &name)
{
    FileBytes bytes(1024, 0x55);
    const auto put = [&bytes](size_t at, std::string_view text) { std::ranges::copy(text, bytes.begin() + static_cast<std::ptrdiff_t>(at)); };
    std::fill(bytes.begin() + 512, bytes.begin() + 512 + 104, uint8_t{0});
    put(512, std::string_view("DLAPP\0\r\n\x02", 9));
    bytes[521] = static_cast<uint8_t>(controller.mcu);
    bytes[522] = static_cast<uint8_t>(controller.board);
    bytes[523] = static_cast<uint8_t>(static_cast<uint16_t>(controller.board) >> 8U);
    put(528, kNext);
    std::fill(bytes.begin() + 560, bytes.begin() + 600, uint8_t{7});
    put(600, name);
    return bytes;
}

FirmwarePackage packageFor(Method method)
{
    const auto &controller = controllerOf(method);
    FirmwarePackage package{firmware(controller, kNext), {}};
    if (method == Method::Dfu) {
        package.record.files = {{"loader.bin", "loader", 0x08000000, 1024, {}}, {"app.bin", "app", 0x08020000, 1024, {}}};
        package.files = {{"loader.bin", FileBytes(1024, 1)}, {"app.bin", imageFor(controller, controller.image)}};
        return package;
    }
    for (const std::string role : {"bootloader", "app"}) {
        const auto name = controller.aux && role == "bootloader" ? std::string("f411_boot_spi") : std::string(controller.image);
        package.record.files.push_back({role + ".bin", role, 0, 1024, {}});
        package.files.emplace(role + ".bin", controller.aux ? imageFor(controller, name) : otaFixture());
    }
    return package;
}

struct Folder
{
    fs::path path = fs::temp_directory_path() / ("drivelink-backup-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Folder() { fs::create_directories(path); }
    ~Folder()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};
} // namespace

TEST_CASE("update method: every one plans, fails and explains itself in the same way")
{
    const Cable cable;
    std::vector<const UpdateMethod *> all{&cable};
    for (const auto &method : methods()) {
        all.push_back(method.get());
        CHECK(methodOf(methods(), method->id()) == method.get());
    }
    CHECK(all.size() == 6);
    CHECK(methodOf(methods(), Method::SerialRom) != nullptr);

    const Link nobody{"tcp://127.0.0.1:1", {.timeout = std::chrono::milliseconds(500)}};
    for (const auto *method : all) {
        CAPTURE(methodName(method->id()));
        const auto item = itemFor(method->id());
        const auto step = method->plan(item);
        CHECK(step.text.size() > 10);
        CHECK(step.text.ends_with('.'));
        CHECK(step.erases.empty() == (method->id() == Method::Ota || method == &cable));
        CHECK(method->afterFailure(item).ends_with('.'));
        if (method->id() != Method::Dfu) { // a board may be in its loader on this PC
            CHECK((method->find().empty() || method == &cable));
        }

        const bool serial = method->id() == Method::SerialRom && method != &cable; // it opens the port by itself
        auto package = packageFor(method->id());
        CHECK(outcome([&] { method->run({item, package, nobody}); }) == (serial ? "port" : "connection"));
        package.record.files.clear();
        CHECK(outcome([&] { method->run({item, package, nobody}); }) == "package");
    }
    // A recovery writes a bootloader and nothing else.
    auto wrong = packageFor(Method::AuxRecover);
    wrong.files.at("bootloader.bin") = wrong.files.at("app.bin");
    CHECK(outcome([&] { methodOf(methods(), Method::AuxRecover)->run({itemFor(Method::AuxRecover), wrong, nobody}); }) == "image");
}

TEST_CASE("update method: a new one is used once it is in the list")
{
    const InstalledApp app{kNow, {kCore, 4, kAuxLink, 4, 2}, {"windows", "", "amd64"}};
    Device device;
    device.info.protocol_version = kCore;
    device.info.firmware_version = kNow;
    device.info.platform.mcu_kind = static_cast<uint8_t>(kS3.mcu);
    device.info.platform.board_id = static_cast<uint16_t>(kS3.board);
    const auto index = indexOf({{kNext, kCore}});
    std::array<std::unique_ptr<const UpdateMethod>, 1> only{std::make_unique<Cable>()};
    const auto plan = makePlan(app, device, {}, &index, only);
    REQUIRE(plan.steps.size() == 3);
    CHECK(plan.steps[2].method == Method::SerialRom);
    CHECK(makePlan(app, device, {}, &index, {}).usersStep()->kind == StepKind::UseCable);
}

TEST_CASE("update backup: files are named for the device and never replaced")
{
    const Folder folder;
    drivelink::DeviceInfo info;
    info.device_id = {1, 2, 3, 4, 5, 6};
    info.firmware_version = kNow;
    const auto time = std::chrono::sys_seconds(std::chrono::seconds(1'800'000'000));
    CHECK(backupPath(folder.path, info, time).filename() == "010203040506_0.3.2_20270115T080000Z.yaml");
    info.name = "Left arm/\xC3\xA4";
    const auto first = backupPath(folder.path, info, time);
    CHECK(first.filename() == "Left_arm____010203040506_0.3.2_20270115T080000Z.yaml");

    writeBackup(first, "a: 1\n");
    CHECK(readText(first, 100) == "a: 1\n");
    const auto second = backupPath(folder.path, info, time);
    CHECK(second != first);
    CHECK(outcome([&] { writeBackup(first, "b: 2\n"); }) == "backup");
    CHECK(readText(first, 100) == "a: 1\n");
    std::ofstream(folder.path / "mine.yaml.new") << "here first";
    CHECK(outcome([&] { writeBackup(folder.path / "mine.yaml", "b: 2\n"); }) == "backup");
    CHECK(readText(folder.path / "mine.yaml.new", 100) == "here first");
    writeBackup(folder.path / "new" / "deep" / "file.yaml", "c: 3\n");
    // A file where a folder should be.
    CHECK(outcome([&] { writeBackup(first / "file.yaml", "d: 4\n"); }) == "backup");
}

TEST_CASE("update error: every code has its name and a next step or a message that says it all")
{
    for (int i = 0; i <= static_cast<int>(Code::Flash); ++i) {
        const auto code = static_cast<Code>(i);
        CHECK(std::string(codeName(code)) != "unknown");
        const auto next = nextStep(code);
        CHECK((next.empty() || next.ends_with('.')));
    }
}
