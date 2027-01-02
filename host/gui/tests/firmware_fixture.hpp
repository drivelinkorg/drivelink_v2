#pragma once
// Shared by the suites of the Firmware page (gui-firmware, gui-restore): host/update with a list, packages and files of the
// test in place of the website, a connection with the page's model, and the shell on both.
#include "../../../protocol/test/ota_fixture.hpp"
#include "../../test/update_fixture.hpp"
#include "app_settings.hpp"
#include "app_updater.hpp"
#include "aux_fixture.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/package.hpp"
#include "firmware_updater.hpp"
#include <QFile>
#include <QFileInfo>
#include <QQmlApplicationEngine>
#include <QtTest>
#include <atomic>
#include <mutex>

namespace drivelink::gui::test {
namespace up = drivelink::update;

inline const update_fixture::Controller kSimAux{"sim_spi", true, hwcaps::McuKind::Esp32s3, static_cast<hwcaps::BoardId>(kSimSpiBoard),
                                         {up::Method::AuxUpdate}};

// 0.3.2 and anything after it, as 0.3.3.
inline std::string nextOf(const std::string &version)
{
    auto parts = up::parseVersion(version).value();
    return parts.major + "." + parts.minor + "." + std::to_string(std::stoi(parts.patch) + 1);
}

// host/update with the list and the packages of a test in place of the website.
struct Website : FirmwareSource {
    mutable std::mutex mutex;
    std::map<up::Channel, up::Index> lists;
    std::map<std::string, up::FirmwarePackage> packages; // by version and image
    std::string listFailure, offline;
    bool gone = false; // the files of the list are deleted
    mutable int asked = 0;
    mutable std::set<std::string> cached; // versions
    std::atomic<bool> held = false;       // a download waits
    QTemporaryDir folder;
    std::string app = appVersion().toStdString();
    std::map<QString, up::FirmwarePackage> own; // files of this computer, by name; any other file is read as it is
    BlockedIo *slowDrive = nullptr;

    template <class F> auto locked(F f) const { const std::lock_guard lock(mutex); return f(); }
    int listed() const { return locked([&] { return asked; }); }

    void add(const std::string &version, const update_fixture::Controller &controller, const Bytes &image, up::Channel channel = up::Channel::Release)
    {
        auto record = update_fixture::firmware(controller, version);
        record.files = {{"app.bin", "app", 0x10000, uint32_t(image.size()), protocol::sha256(image)}};
        auto &list = lists[channel];
        list.channel = channel;
        list.published = "2027-01-02T12:00:00Z";
        auto entry = std::ranges::find(list.versions, version, &up::IndexVersion::version);
        if (entry == list.versions.end()) {
            up::IndexVersion made;
            made.version = version;
            made.published = "2027-01-01T12:00:00Z";
            made.changelog = "- Smoother starts of <b>every motor</b>\n- The watchdog of an aux controller names its cause";
            entry = list.versions.insert(list.versions.begin(), made);
        }
        entry->packages.push_back({controller.image, record, {{"x.zip", "https://test.invalid/x.zip", uint32_t(image.size()), {}}}});
        packages[version + controller.image] = {record, {{"app.bin", image}}};
    }

    up::Updater updater() const
    {
        const std::filesystem::path base(folder.path().toStdU16String());
        return up::Updater(up::ownApp(app), {}, {base / "cache", base / "state", base / "backups"});
    }
    up::Listing list(up::Channel channel, const up::CancelCheck & /*cancelled*/) const override
    {
        return locked([&]() -> up::Listing {
            ++asked;
            if (!listFailure.empty()) {
                throw up::UpdateError(up::Code::Network, listFailure);
            }
            const auto found = lists.find(channel);
            if (found == lists.end()) {
                throw up::UpdateError(up::Code::NoVersion, "no list");
            }
            return {found->second, offline};
        });
    }
    // The file that the user chooses by this name.
    QString addFile(const QString &name, const update_fixture::Controller &controller, const std::string &version, const Bytes &image)
    {
        auto record = update_fixture::firmware(controller, version);
        record.files = {{"app.bin", "app", 0x10000, uint32_t(image.size()), protocol::sha256(image)}};
        const auto path = folder.filePath(name);
        if (!writeFile(path)) {
            qFatal("cannot write the test file");
        }
        const std::lock_guard lock(mutex);
        own[name] = {record, {{"app.bin", image}}};
        return path;
    }
    up::Plan plan(const up::Device &device, const up::Request &request, const up::Index *index) const override
    {
        return up::makePlan(up::ownApp(app), device, request, index, up::methods());
    }
    up::FirmwarePackage open(const QString &path, const std::vector<up::Index> & /*lists*/) const override
    {
        if (slowDrive) {
            slowDrive->hook(path)(path);
        }
        return locked([&] {
            const auto found = own.find(QFileInfo(path).fileName());
            const auto known = up::ownApp(app);
            return found != own.end() ? found->second : up::openFile(std::filesystem::path(path.toStdU16String()), {{}, known.version, known.speaks});
        });
    }
    bool downloaded(const up::Plan &plan, const up::CancelCheck & /*cancelled*/) const override
    {
        return locked([&] { return cached.contains(plan.version); });
    }
    std::vector<up::FirmwarePackage> load(const up::Plan &plan, const up::RunOptions &options) const override
    {
        options.progress(0, {"download", 1000, 4000});
        while (held) {
            QThread::msleep(5);
            if (options.cancelled()) {
                throw up::UpdateError(up::Code::Cancelled, "cancelled");
            }
        }
        return locked([&] {
            if (gone) {
                up::UpdateError error(up::Code::Server, "the server answered 404");
                error.http_status = 404;
                throw error;
            }
            std::vector<up::FirmwarePackage> files;
            for (const auto &item : plan.items) {
                files.push_back(item.file ? *item.file : packages.at(plan.version + item.firmware.record.name));
            }
            cached.insert(plan.version);
            return files;
        });
    }
    up::RunResult run(const up::Plan &plan, const std::vector<up::FirmwarePackage> &firmware, const up::Link &link,
                      const up::RunOptions &options) const override
    {
        return updater().run(plan, firmware, link, options);
    }
    int backups() const { return int(QDir(folder.filePath("backups")).entryList(QDir::Files).size()); }
};

inline std::string versionAt(const QString &endpoint)
{
    Session session(endpoint.toStdString());
    return Client(session).info().firmware_version;
}
inline Bytes mainImage(const std::string &version, size_t size = 60'000)
{
    return otaFixture(size, 77, 1, kOtaFixtureHwcapsHash, "esp32s3", version);
}

// A connection and the page's model.
struct Rig {
    QTemporaryDir dir;
    LocalConnection connection;
    std::shared_ptr<Website> site = std::make_shared<Website>();
    std::unique_ptr<FirmwareUpdater> firmware;
    Rig() { connection.setSettingsPath(path()); }
    QString path() const { return dir.filePath("gui.ini"); }
    FirmwareUpdater &open(const QString &version = QStringLiteral("0.3.2"), bool network = true)
    {
        firmware = std::make_unique<FirmwareUpdater>(connection, path(), version, site, network);
        return *firmware;
    }
    QString state() const { return firmware->list()["state"].toString(); }
    QString device() const { return firmware->device()["state"].toString(); }
    bool connectTo(const QString &endpoint)
    {
        connection.connectTo(endpoint);
        return waitFor([&] { return connection.armEnabled() && connection.otaStatus().has_value(); }, 20000);
    }
    // The page with the newest version selected, ready to install.
    bool planned(const std::string &version)
    {
        return waitFor([&] {
            return device() == "ready" && firmware->plan()["version"].toString().toStdString() == version && firmware->blocked().isEmpty();
        }, 20000);
    }
    // Connects to this device, with the version after its own on the website, and shows the page ready to install that.
    // The version, or an empty text when it didn't get there.
    std::string prepare(const QString &endpoint, size_t size = 60'000)
    {
        const auto next = nextOf(versionAt(endpoint));
        site->add(next, update_fixture::kS3, mainImage(next, size));
        if (!firmware) {
            open();
        }
        if (!connectTo(endpoint)) {
            return {};
        }
        firmware->setShown(true);
        return planned(next) ? next : std::string();
    }
    // Connects, and shows the tab Files once the device was read. The website has no list, and none is needed.
    bool showsFiles(const QString &endpoint, bool auxes = true)
    {
        open();
        if (!connectTo(endpoint) || (auxes && !settled(connection))) {
            return false;
        }
        firmware->setShown(true);
        firmware->setChannel("files");
        return waitFor([&] { return device() == "ready"; }, 20000);
    }
    QString title() const { return firmware->job()["title"].toString(); }
    bool writes() const
    {
        return waitFor([&] { return firmware->job()["progressLabel"].toString() == "Writing" && firmware->job()["percent"].toInt() > 0; }, 20000);
    }
    bool ended() const { return waitFor([&] { return !firmware->installing(); }, 60000); }
    QString told() const { return title() + " / " + firmware->job()["headline"].toString() + " / " + firmware->job()["explanation"].toString(); }
};
// A device whose update loses the configuration, so that its confirmation is held back.
struct Losing : Fixture {
    Losing() : Fixture(false, false, false, 0, nullptr, nullptr, {"--update-loses-config"})
    {
        configure([](Client &c) { c.add(112, "driven", 0); c.system(5); });
    }
};
// The shell as main.cpp builds it.
struct FirmwareShell : Rig {
    SafetyKeys keys;
    AppSettings settings{dir.filePath("app.ini")};
    QQmlApplicationEngine engine;
    QQuickWindow *window = nullptr;
    bool load()
    {
        initShellResources();
        if (!firmware) {
            open();
        }
        window = loadShell(engine, connection, keys, {{"appSettings", &settings}, {"firmwareUpdater", firmware.get()}});
        if (window) {
            window->resize(1920, 1200);
        }
        return window != nullptr;
    }
    QQuickItem *item(const char *name) const { return shownItem(window, name); }
    QString text(const char *name) const { return item(name) ? item(name)->property("text").toString() : QString(); }
    bool enabled(const char *name) const { return item(name) && item(name)->isEnabled(); }
    bool click(const char *name) { return clickItem(window, name); }
    bool shot(const char *name) { return shotInBothThemes(engine, window, name); }
};
} // namespace drivelink::gui::test
