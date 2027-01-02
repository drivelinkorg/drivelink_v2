// The Firmware page: what it says about versions and installations, the link that the window gives away for one, and
// whole installations on vdev. Planning and installing are host/update's; only the list and the downloads are replaced.
// DRIVELINK_TEST_SHOTS=<folder> keeps a picture of each state.
#include "../../../protocol/test/ota_fixture.hpp"
#include "../../test/update_fixture.hpp"
#include "app_settings.hpp"
#include "app_updater.hpp"
#include "aux_fixture.hpp"
#include "drivelink/update/error.hpp"
#include "firmware_updater.hpp"
#include <QFile>
#include <QQmlApplicationEngine>
#include <QSettings>
#include <QSignalSpy>
#include <QtTest>
#include <atomic>
#include <mutex>

using namespace drivelink;
using namespace drivelink::gui;
using namespace drivelink::gui::test;
namespace up = drivelink::update;

namespace {
const update_fixture::Controller kSimAux{"sim_spi", true, hwcaps::McuKind::Esp32s3, static_cast<hwcaps::BoardId>(kSimSpiBoard),
                                         {up::Method::AuxUpdate}};

// 0.3.2 and anything after it, as 0.3.3.
std::string nextOf(const std::string &version)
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
    up::Plan plan(const up::Device &device, const up::Request &request, const up::Index &index) const override
    {
        return up::makePlan(up::ownApp(app), device, request, &index, up::methods());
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
                files.push_back(packages.at(plan.version + item.firmware.record.name));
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

std::string versionAt(const QString &endpoint)
{
    Session session(endpoint.toStdString());
    return Client(session).info().firmware_version;
}
Bytes mainImage(const std::string &version, size_t size = 60'000)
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
    QString title() const { return firmware->job()["title"].toString(); }
    bool writes() const
    {
        return waitFor([&] { return firmware->job()["progressLabel"].toString() == "Writing" && firmware->job()["percent"].toInt() > 0; }, 20000);
    }
    bool ended() const { return waitFor([&] { return !firmware->installing(); }, 60000); }
    QString told() const { return title() + " / " + firmware->job()["headline"].toString() + " / " + firmware->job()["explanation"].toString(); }
};
// A device that isn't there, for the views.
up::Device deviceOf(const std::string &version, bool aux)
{
    up::Device device;
    device.info.protocol_version = update_fixture::kCore;
    device.info.firmware_version = version;
    device.info.image = "esp32s3";
    device.info.name = "bench";
    device.info.platform.mcu_kind = uint8_t(hwcaps::McuKind::Esp32s3);
    device.info.platform.board_id = uint16_t(hwcaps::BoardId::Esp32s3Devkit);
    if (aux) {
        up::AuxNode node;
        node.label = "arm";
        node.installed.instance = 0;
        node.installed.version = version;
        node.installed.board = uint16_t(hwcaps::BoardId::WeactBlackpillF411AuxSpi);
        node.installed.mcu = uint16_t(hwcaps::McuKind::Stm32f411);
        node.installed.bus = up::AuxBus{};
        device.auxes.push_back(node);
    }
    return device;
}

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

// The shell after an installation that lost the device's configuration.
struct LostConfiguration : FirmwareShell {
    Fixture fixture{false, false, false, 0, nullptr, nullptr, {"--update-loses-config"}};
    bool install()
    {
        fixture.configure([](Client &c) { c.add(112, "driven", 0); c.system(5); });
        if (!load() || prepare(fixture.endpoint).empty() || !click("navFirmware")) {
            return false;
        }
        firmware->install();
        return ended() && firmware->job()["heldBack"].toBool();
    }
};

// The shell with the card of a device that speaks an older core version.
struct Mismatch : FirmwareShell {
    Fixture fixture{false, false, false, 0, nullptr, nullptr, {"--core-version", "12"}};
    bool refused()
    {
        if (!load()) {
            return false;
        }
        connection.connectTo(fixture.endpoint);
        return waitFor([&] { return item("mismatchUpdate") != nullptr; }, 15000);
    }
};
} // namespace

class FirmwareTests : public QObject {
    Q_OBJECT
private slots:
    // --- What the page says -----------------------------------------------------------

    void rowsOfTheList()
    {
        const auto device = deviceOf("0.3.2", false);
        auto list = update_fixture::indexOf({{"0.3.3", update_fixture::kCore}, {"0.3.2", update_fixture::kCore}});
        const auto plan = [&](const std::string &version) { return up::makePlan(up::ownApp("0.3.3"), device, {.version = version}, &list, up::methods()); };
        const auto next = plan("0.3.3");
        auto row = versionRow(list.versions[0], &device, &next);
        QCOMPARE(row["label"].toString(), QString("Fits"));
        QCOMPARE(row["tone"].toString(), QString("ok"));
        const auto same = plan("0.3.2");
        row = versionRow(list.versions[1], &device, &same);
        QVERIFY(row["installed"].toBool());
        QCOMPARE(row["label"].toString(), QString("Installed"));
        QCOMPARE(versionRow(list.versions[0], &device, nullptr)["label"].toString(), QString("No firmware for this board"));
        QCOMPARE(versionRow(list.versions[0], nullptr, nullptr)["label"].toString(), QString());
        list.versions[0].withdrawn = "Motors start at full speed.";
        QCOMPARE(versionRow(list.versions[0], nullptr, nullptr)["label"].toString(), QString("Withdrawn"));
    }
    void aPlanAndItsSteps()
    {
        const auto device = deviceOf("0.3.2", true);
        auto list = update_fixture::indexOf({{"0.3.3", update_fixture::kCore}});
        const auto view = [&](const up::Request &request) {
            return planView(up::makePlan(up::ownApp("0.3.3"), device, request, &list, up::methods()), device);
        };
        auto shown = view({});
        QCOMPARE(shown["version"].toString(), QString("0.3.3"));
        QCOMPARE(shown["steps"].toList().size(), 4); // download, backup, main, aux
        QVERIFY2(!shown["steps"].toList()[0].toMap()["byUser"].toBool(), qPrintable(shown["steps"].toList()[0].toMap()["text"].toString()));
        QVERIFY(shown["steps"].toList()[3].toMap()["erases"].toString().contains("arm"));
        QCOMPARE(shown["size"].toULongLong(), 4096ULL);
        QVERIFY(!shown["canLeaveAuxes"].toBool());
        QCOMPARE(view({.version = {}, .backup = false})["steps"].toList().size(), 3);

        // No firmware for the aux in this version: the user decides.
        std::erase_if(list.versions[0].packages, [](const up::IndexPackage &package) { return package.name == "f411_spi"; });
        shown = view({});
        QVERIFY(shown["canLeaveAuxes"].toBool());
        QVERIFY(shown["steps"].toList()[0].toMap()["text"].toString().startsWith("arm: "));
        QCOMPARE(shown["tone"].toString(), QString("pending"));
        shown = view({.version = {}, .main_only = true});
        QVERIFY(!shown["canLeaveAuxes"].toBool());
        QCOMPARE(shown["verdict"].toString(), QString("fits_with_note"));
        QVERIFY(shown["findings"].toList()[0].toMap()["text"].toString().startsWith("arm: "));
        QCOMPARE(shown["badge"].toString(), QString("Fits, with a note"));

        // An older device has no backup, and says so.
        auto older = deviceOf("0.3.0", false);
        older.info.protocol_version = update_fixture::kOlderCore;
        older.info.update_only = true;
        QVERIFY(!planView(up::makePlan(up::ownApp("0.3.3"), older, {}, &list, up::methods()), older)["canBackUp"].toBool());

        const auto boards = boardRows(device);
        QCOMPARE(boards.size(), 2);
        QCOMPARE(boards[1].toMap()["title"].toString(), QString("arm"));
        auto mixed = device;
        mixed.auxes[0].installed.version = "0.3.1";
        QVERIFY(boardRows(mixed)[1].toMap()["detail"].toString().contains("blocks ARM"));
        mixed.auxes[0].installed.version.clear();
        QVERIFY(boardRows(mixed)[1].toMap()["detail"].toString().contains("doesn't answer"));
    }
    void aJobFromStartToEnd()
    {
        const auto device = deviceOf("0.3.2", true);
        const auto list = update_fixture::indexOf({{"0.3.3", update_fixture::kCore}});
        FirmwareJob job;
        job.plan = up::makePlan(up::ownApp("0.3.3"), device, {}, &list, up::methods());
        job.before = "0.3.2";
        const auto states = [&] {
            QStringList all;
            const auto view = jobView(job, {});
            for (const auto &step : view["steps"].toList()) {
                all << step.toMap()["state"].toString();
            }
            return all.join(' ');
        };
        job.progress = {"download", 1, 4};
        QCOMPARE(states(), QString("active pending pending pending"));
        QCOMPARE(jobView(job, {})["percent"].toInt(), 25);
        QVERIFY(jobView(job, {})["canAbort"].toBool());
        job.state = FirmwareJob::State::Running;
        job.step = 2;
        job.progress = {"write", 5, 10};
        QCOMPARE(states(), QString("pass pass active pending"));
        job.progress = {"restart", 0, 0};
        QVERIFY(!jobView(job, {})["canAbort"].toBool());

        job.state = FirmwareJob::State::HeldBack;
        job.changed = true;
        job.failure = {"it isn't confirmed: the layout is missing", "", up::Code::HeldBack, false};
        job.result.backup = "backup.yaml";
        auto view = jobView(job, "wait");
        QVERIFY(view["heldBack"].toBool());
        QCOMPARE(states(), QString("pass pending pending pending"));
        QCOMPARE(view["confirmBlocked"].toString(), QString("wait"));
        QVERIFY(view["explanation"].toString().contains("go back to 0.3.2"));
        QVERIFY(view["note"].toString().contains("backup.yaml"));
        job.state = FirmwareJob::State::Kept;
        job.older = true;
        view = jobView(job, {});
        QVERIFY(view["canComplete"].toBool());
        QVERIFY(view["explanation"].toString().contains("Auto-assign all") && view["explanation"].toString().contains("BNO055"));
        job.state = FirmwareJob::State::Failed;
        job.failure = {"the aux doesn't answer", "Check its power.", up::Code::Server, false};
        job.step = 3;
        job.result.done = {{1, "saved"}, {2, "runs"}};
        QCOMPARE(states(), QString("pass pass pass fail"));
        QVERIFY(jobView(job, {})["explanation"].toString().contains("Check its power."));
        job = {};
        job.state = FirmwareJob::State::Cancelled;
        QCOMPARE(jobView(job, {})["headline"].toString(), QString("Nothing was installed."));
    }

    // --- The list ---------------------------------------------------------------------

    void theListIsLoadedOnceAnHour()
    {
        Rig rig;
        rig.site->add("0.3.3", update_fixture::kS3, mainImage("0.3.3"));
        auto now = QDateTime::currentDateTime();
        auto &page = rig.open();
        page.setNowForTest([&] { return now; });
        QTest::qWait(50);
        QCOMPARE(rig.site->listed(), 0); // nothing before the page is shown
        page.setShown(true);
        QVERIFY(waitFor([&] { return rig.state() == "ready"; }));
        QCOMPARE(page.versions().size(), 1);
        QCOMPARE(page.selected(), QString("0.3.3"));
        QVERIFY(!page.blocked().isEmpty()); // no device
        page.setShown(false);
        page.setShown(true);
        QTest::qWait(50);
        QCOMPARE(rig.site->listed(), 1);
        page.refresh();
        QVERIFY(waitFor([&] { return rig.site->listed() == 2 && rig.state() == "ready"; }));
        now = now.addSecs(3601);
        page.setShown(false);
        page.setShown(true);
        QVERIFY(waitFor([&] { return rig.site->listed() == 3 && rig.state() == "ready"; }));

        // The other channel has none yet. The choice isn't stored.
        page.setChannel("main");
        QVERIFY(waitFor([&] { return rig.state() == "none"; }));
        QVERIFY(page.versions().isEmpty());
        QCOMPARE(QSettings(rig.path(), QSettings::IniFormat).allKeys().filter("channel"), QStringList());
        QCOMPARE(rig.open().channel(), QString("release"));
    }
    void aFailedListKeepsTheOldOne()
    {
        Rig rig;
        rig.site->add("0.3.3", update_fixture::kS3, mainImage("0.3.3"));
        rig.site->offline = "there is no connection";
        auto &page = rig.open();
        page.setShown(true);
        QVERIFY(waitFor([&] { return rig.state() == "ready"; }));
        QCOMPARE(page.list()["offline"].toString(), QString("there is no connection"));
        page.setShown(false);
        page.setShown(true); // nor is the list of before
        QVERIFY(waitFor([&] { return rig.site->listed() == 2 && rig.state() == "ready"; }));
        rig.site->locked([&] { rig.site->listFailure = "the server can't be reached"; });
        page.refresh();
        QVERIFY(waitFor([&] { return rig.state() == "failed"; }));
        QVERIFY(page.list()["error"].toString().contains("can't be reached"));
        QCOMPARE(page.versions().size(), 1);
        page.setShown(false);
        page.setShown(true); // a failure isn't an answer
        QVERIFY(waitFor([&] { return rig.site->listed() == 4; }));
    }
    void theChannelOfSettings()
    {
        Rig rig;
        QCOMPARE(rig.open("0.3.3-main.5+g5555555").channel(), QString("main"));
        QCOMPARE(rig.open("0.3.2+gabcdef0.dirty").channel(), QString("main"));
        auto &page = rig.open("0.3.2");
        QCOMPARE(page.channel(), QString("release"));
        AppUpdater(rig.path(), "0.3.2", libraryUpdates("0.3.2", false)).setChannel("main");
        if (updateChannel(rig.path(), "0.3.2") == up::Channel::Main) { // no updates of DriveLink on this system otherwise
            page.setShown(true);
            QCOMPARE(page.channel(), QString("main"));
            QVERIFY(waitFor([&] { return rig.state() == "none"; }));
        }
        const int listed = rig.site->listed();
        auto &render = rig.open("0.3.2", false);
        render.setShown(true);
        render.refresh();
        QTest::qWait(50);
        QCOMPARE(rig.site->listed(), listed);
        QCOMPARE(rig.state(), QString());
    }

    // --- The link ---------------------------------------------------------------------

    void theLinkIsGivenAwayAndTakenBack()
    {
        Fixture fixture;
        Rig rig;
        auto &c = rig.connection;
        QVERIFY(rig.connectTo(fixture.endpoint));
        QSignalSpy free(&c, &LocalConnection::handedOver);
        QVERIFY(c.prepareHandOver());
        QVERIFY(!c.prepareHandOver());
        QVERIFY(!c.armEnabled());
        QVERIFY(c.armBlockedReason().contains("installed"));
        QVERIFY(!c.actionBlocked()["save"].toString().isEmpty());
        c.takeBack(true); // it never left
        QVERIFY(waitFor([&] { return c.armEnabled(); }));
        QCOMPARE(free.size(), 0);

        QVERIFY(c.prepareHandOver() && c.handOver());
        QVERIFY(waitFor([&] { return free.size() == 1; }));
        QVERIFY(!c.linked() && !c.linkLost() && !c.reconnecting());
        c.connectTo(fixture.endpoint); // refused, as is Retry
        c.retry();
        QVERIFY(!c.linked() && !c.loading());
        const auto link = c.handOverLink();
        QCOMPARE(QString::fromStdString(link.endpoint), fixture.endpoint);
        {
            Session other(link.endpoint, link.options);
            QVERIFY(!Client(other).info().firmware_version.empty());
        }
        c.takeBack(true);
        QVERIFY(waitFor([&] { return c.armEnabled(); }, 20000));
        QVERIFY(!c.handingOver());
    }
    // The list on the Device page follows the device: what its restart lost isn't unsaved any more.
    void unsavedChangesAreKeptOnlyWithoutARestart()
    {
        Fixture fixture;
        Rig rig;
        auto &c = rig.connection;
        QSignalSpy free(&c, &LocalConnection::handedOver);
        QVERIFY(rig.connectTo(fixture.endpoint));
        c.rename("bench");
        QVERIFY(waitFor([&] { return c.unsaved() && !c.configBusy() && c.armEnabled(); }));
        QCOMPARE(c.unsavedChanges().size(), 1);
        for (const bool restart : {false, true}) {
            QVERIFY(waitFor([&] { return c.handOverBlocked().isEmpty(); })); // once the update status is read again
            QVERIFY(c.prepareHandOver() && c.handOver());
            QVERIFY(waitFor([&] { return free.size() == 1; }));
            free.clear();
            if (restart) {
                Session other(fixture.endpoint.toStdString());
                Client(other).system(5);
            }
            c.takeBack(true);
            QVERIFY(waitFor([&] { return c.armEnabled(); }, 20000));
            QCOMPARE(c.unsaved(), !restart);
            QCOMPARE(c.unsavedChanges().size(), restart ? 0 : 1);
        }
    }
    void anArmedDeviceKeepsTheLink()
    {
        Fixture fixture;
        Rig rig;
        auto &c = rig.connection;
        QVERIFY(rig.connectTo(fixture.endpoint));
        c.arm();
        QVERIFY(waitFor([&] { return c.armState() == 1; }));
        QVERIFY(!c.handOverBlocked().isEmpty());
        QVERIFY(!c.prepareHandOver());
        QVERIFY(!c.readForUpdate([](const DeviceRead &) { QFAIL("read while armed"); }));
        c.disarm();
        QVERIFY(waitFor([&] { return c.armState() == 0 && c.armEnabled(); }));
        QVERIFY(c.prepareHandOver());
        c.arm();
        QTest::qWait(100);
        QCOMPARE(c.armState(), 0);
    }
    void aLostDeviceEndsWithRetry()
    {
        auto fixture = std::make_unique<Fixture>();
        Rig rig;
        auto &c = rig.connection;
        QVERIFY(rig.connectTo(fixture->endpoint));
        c.setReconnectWindow(1500);
        QSignalSpy free(&c, &LocalConnection::handedOver);
        QVERIFY(c.prepareHandOver());
        fixture.reset(); // gone before it is given away
        QVERIFY(waitFor([&] { return !c.ready(); }, 15000));
        QVERIFY(!c.handOver());
        QVERIFY(!c.handingOver());

        fixture = std::make_unique<Fixture>();
        QVERIFY(waitFor([&] { return !c.linked(); }));
        c.disconnectDevice();
        QVERIFY(rig.connectTo(fixture->endpoint));
        QVERIFY(c.prepareHandOver() && c.handOver());
        QVERIFY(waitFor([&] { return free.size() == 1; }));
        fixture.reset();
        c.takeBack(true);
        QVERIFY(c.reconnecting());
        QVERIFY(waitFor([&] { return c.linkLost(); }, 20000)); // the shell offers Retry
    }

    // --- Installations ----------------------------------------------------------------

    void aMainAndItsAux()
    {
        AuxFixture fixture;
        Rig rig;
        const auto now = versionAt(fixture.endpoint);
        const auto next = nextOf(now);
        rig.site->add(next, update_fixture::kS3, mainImage(next));
        rig.site->add(next, kSimAux, imageBytes(20'000, next.c_str()));
        auto &page = rig.open();
        QVERIFY(rig.connectTo(fixture.endpoint));
        QCOMPARE(rig.device(), QString("waiting"));
        QVERIFY(settled(rig.connection));
        page.setShown(true);
        QVERIFY2(rig.planned(next), qPrintable(page.blocked() + page.device()["error"].toString() + page.plan()["error"].toString()));
        QCOMPARE(page.device()["boards"].toList().size(), 2);
        QCOMPARE(page.plan()["steps"].toList().size(), 4);
        QVERIFY(!page.versions()[0].toMap()["downloaded"].toBool());

        QSignalSpy gone(&rig.connection, &LocalConnection::handedOver);
        page.install();
        QVERIFY(page.installing() && !rig.connection.armEnabled());
        page.install(); // once
        QVERIFY(rig.ended());
        QVERIFY2(rig.title() == "Installed " + QString::fromStdString(next), qPrintable(rig.told()));
        QCOMPARE(gone.size(), 1);
        QCOMPARE(rig.site->backups(), 1);
        const auto told = QStringLiteral("%1 → %2").arg(QString::fromStdString(now), QString::fromStdString(next));
        QVERIFY(waitFor([&] { return rig.connection.ready(); }, 20000));
        QVERIFY2(rig.connection.firmware()["lastUpdate"].toString().endsWith(told), qPrintable(rig.connection.firmware()["lastUpdate"].toString()));
        for (const auto &step : page.job()["steps"].toList()) {
            QCOMPARE(step.toMap()["state"].toString(), QString("pass"));
        }
        // The window is connected again, and the page reads the device again.
        // Not armEnabled(): vdev's main keeps its own version, so there the new aux blocks ARM.
        QVERIFY(waitFor([&] { return rig.connection.ready() && rig.device() == "ready"; }, 20000));
        QVERIFY(QString::fromStdString(rig.connection.snapshot()->info.firmware_version).startsWith(QString::fromStdString(next)));
        QVERIFY(waitFor([&] { return page.versions()[0].toMap()["downloaded"].toBool(); }));
        QCOMPARE(page.device()["boards"].toList()[1].toMap()["version"].toString().toStdString(), next);
        page.closeJob();
        QVERIFY(page.job().isEmpty());
    }
    void theOtherMain()
    {
        AuxFixture fixture({}, "weact_mini_stm32h723");
        Rig rig;
        DeviceInfo info;
        {
            Session session(fixture.endpoint.toStdString());
            info = Client(session).info();
        }
        const auto next = nextOf(info.firmware_version);
        rig.site->add(next, update_fixture::kH723, h723OtaFixture(info.platform.board_id, info.platform.hwcaps_hash, 60'000, 11, next));
        rig.site->add(next, kSimAux, imageBytes(20'000, next.c_str()));
        auto &page = rig.open();
        QVERIFY(rig.connectTo(fixture.endpoint) && settled(rig.connection));
        page.setShown(true);
        QVERIFY2(rig.planned(next), qPrintable(page.blocked() + page.plan()["error"].toString()));
        page.setBackup(false);
        page.install();
        QVERIFY(rig.ended());
        QVERIFY2(rig.title().startsWith("Installed"), qPrintable(rig.told()));
        QCOMPARE(rig.site->backups(), 0);
        QVERIFY(waitFor([&] { return rig.connection.ready() && rig.device() == "ready"; }, 20000));
        QCOMPARE(page.device()["boards"].toList()[1].toMap()["version"].toString().toStdString(), next);
    }
    void onlyTheMain()
    {
        AuxFixture fixture;
        Rig rig;
        const auto next = nextOf(versionAt(fixture.endpoint));
        rig.site->add(next, update_fixture::kS3, mainImage(next));
        auto &page = rig.open();
        QVERIFY(rig.connectTo(fixture.endpoint) && settled(rig.connection));
        page.setShown(true);
        QVERIFY(waitFor([&] { return page.plan()["canLeaveAuxes"].toBool(); }, 20000));
        QVERIFY(!page.blocked().isEmpty());
        page.install();
        QVERIFY(!page.installing());
        page.setMainOnly(true);
        QVERIFY(rig.planned(next));
        page.install();
        QVERIFY(rig.ended());
        QVERIFY2(rig.title().startsWith("Installed"), qPrintable(rig.told()));
    }
    // It has no connection in this window: the page reads it and installs on its own.
    void anOlderDevice()
    {
        Fixture fixture(false, false, false, 0, nullptr, nullptr, {"--core-version", "12"});
        Rig rig;
        const auto next = nextOf(appVersion().toStdString());
        rig.site->add(next, update_fixture::kS3, mainImage(next));
        auto &page = rig.open();
        rig.connection.connectTo(fixture.endpoint);
        QVERIFY(waitFor([&] { return rig.connection.olderDevice(); }, 15000));
        QCOMPARE(rig.connection.mismatch()["device"].toInt(), 12);
        page.setShown(true);
        QVERIFY2(rig.planned(next), qPrintable(page.blocked() + page.device()["error"].toString()));
        QVERIFY(page.device()["older"].toBool());
        QVERIFY(!page.plan()["canBackUp"].toBool());
        QVERIFY(!rig.connection.linked());
        page.install();
        QVERIFY(rig.ended());
        QVERIFY2(rig.title().startsWith("Installed"), qPrintable(rig.told()));
        // Now it speaks this version, so the window connects.
        QVERIFY(waitFor([&] { return rig.connection.ready(); }, 20000));
        QVERIFY(!rig.connection.olderDevice());
    }
    void aLostConfiguration_data()
    {
        QTest::addColumn<bool>("keep");
        QTest::newRow("keep") << true;
        QTest::newRow("go back") << false;
    }
    void aLostConfiguration()
    {
        QFETCH(const bool, keep);
        Fixture fixture(false, false, false, 0, nullptr, nullptr, {"--update-loses-config"});
        fixture.configure([](Client &c) { c.add(112, "driven", 0); c.system(5); });
        Rig rig;
        const auto now = versionAt(fixture.endpoint);
        const auto next = rig.prepare(fixture.endpoint);
        QVERIFY2(!next.empty(), qPrintable(rig.firmware->blocked()));
        auto &page = *rig.firmware;
        page.install();
        QVERIFY(rig.ended());
        QVERIFY2(page.job()["heldBack"].toBool(), qPrintable(rig.told()));
        QVERIFY(page.job()["note"].toString().contains(".yaml"));
        QVERIFY(waitFor([&] { return page.job()["confirmBlocked"].toString().isEmpty(); }, 20000));
        if (keep) {
            page.keep();
            QVERIFY(waitFor([&] { return page.job()["canComplete"].toBool(); }));
            QVERIFY(!rig.connection.otaStatus()->pending_confirm);
        } else {
            page.goBack();
            QVERIFY(page.job().isEmpty());
            QVERIFY(waitFor([&] { return rig.connection.ready() && rig.connection.snapshot()->info.firmware_version == now; }, 20000));
            QVERIFY(rig.connection.firmware()["lastUpdate"].toString().contains("rolled back"));
        }
    }
    // An image that the other dialog installed earlier says nothing about this build.
    void keptAfterAnEarlierImage()
    {
        Fixture fixture(false, false, false, 0, nullptr, nullptr, {"--update-loses-config"});
        fixture.configure([](Client &c) { c.add(112, "driven", 0); c.system(5); });
        Rig rig;
        auto &c = rig.connection;
        const auto now = versionAt(fixture.endpoint);
        const auto next = nextOf(now);
        rig.site->add(next, update_fixture::kS3, mainImage(next));
        QVERIFY(rig.connectTo(fixture.endpoint));
        QFile image(rig.dir.filePath("earlier.bin"));
        const auto bytes = otaFixture(4096, 78, 1, kOtaFixtureHwcapsHash, "esp32s3", "0.3.0"); // another build
        QVERIFY(image.open(QIODevice::WriteOnly));
        image.write(reinterpret_cast<const char *>(bytes.data()), qint64(bytes.size()));
        image.close();
        QVERIFY(inspected(c, image.fileName())["ok"].toBool());
        c.startUpdate(false);
        QVERIFY(waitFor([&] { return c.ota()["phase"] == "unconfirmed"; }, 30000));
        c.closeUpdate();
        c.rollBackFirmware();
        QVERIFY(waitFor([&] { return c.armEnabled() && c.snapshot()->info.firmware_version == now; }, 30000));

        auto &page = rig.open();
        page.setShown(true);
        QVERIFY2(rig.planned(next), qPrintable(page.blocked()));
        page.install();
        QVERIFY(rig.ended());
        QVERIFY2(page.job()["heldBack"].toBool(), qPrintable(rig.told()));
        QVERIFY(waitFor([&] { return page.job()["confirmBlocked"].toString().isEmpty(); }, 20000));
        page.keep();
        QVERIFY2(waitFor([&] { return page.job()["canComplete"].toBool(); }), qPrintable(c.lastError()["text"].toString()));
    }
    void nothingIsInstalled()
    {
        Fixture fixture;
        Rig rig;
        const auto next = rig.prepare(fixture.endpoint);
        QVERIFY(!next.empty());
        auto &page = *rig.firmware;
        QSignalSpy free(&rig.connection, &LocalConnection::handedOver);

        // Cancelled while it downloads: the window kept its connection.
        rig.site->held = true;
        page.install();
        QVERIFY(waitFor([&] { return page.job()["percent"].toInt() == 25; }));
        page.abort();
        QVERIFY(rig.ended());
        QCOMPARE(rig.title(), QString("Cancelled"));
        QVERIFY(waitFor([&] { return rig.connection.armEnabled(); }));
        page.closeJob();

        // The files left the website: the list is loaded again.
        rig.site->held = false;
        rig.site->locked([&] { rig.site->gone = true; });
        const int listed = rig.site->listed();
        QVERIFY(rig.planned(next));
        page.install();
        QVERIFY(rig.ended());
        QVERIFY(page.job()["explanation"].toString().contains("no longer offered"));
        QVERIFY(waitFor([&] { return rig.site->listed() == listed + 1; }));
        page.closeJob();
        QCOMPARE(free.size(), 0);

        // The device goes away while it downloads.
        rig.site->locked([&] { rig.site->gone = false; });
        rig.site->held = true;
        QVERIFY(rig.planned(next));
        page.install();
        QVERIFY(page.installing());
        rig.connection.disconnectDevice();
        QVERIFY(rig.ended());
        QVERIFY2(rig.told().contains("was disconnected"), qPrintable(rig.told()));
        QVERIFY(!rig.connection.handingOver());
        QCOMPARE(free.size(), 0);
    }
    void aDeviceLostWhileItInstalls()
    {
        auto fixture = std::make_unique<Fixture>();
        Rig rig;
        QVERIFY(!rig.prepare(fixture->endpoint, 900'000).empty());
        rig.connection.setReconnectWindow(1500);
        auto &page = *rig.firmware;
        page.install();
        QVERIFY(rig.writes());
        fixture.reset();
        QVERIFY(rig.ended());
        QCOMPARE(rig.title(), QString("Installation failed"));
        QVERIFY(page.job()["note"].toString().contains(".yaml"));
        QVERIFY(waitFor([&] { return rig.connection.linkLost(); }, 20000));
    }

    // --- The shell --------------------------------------------------------------------

    void thePageWithoutADevice()
    {
        FirmwareShell h;
        h.site->add("0.3.3", update_fixture::kS3, mainImage("0.3.3"));
        h.site->locked([&] { h.site->listFailure = "the server can't be reached"; });
        QVERIFY(h.load());
        QVERIFY(h.click("navFirmware"));
        QVERIFY(waitFor([&] { return h.text("firmwareListError").startsWith("The server can't be reached"); }));
        QVERIFY(!h.item("connectPage"));
        QVERIFY(h.shot("list-failed"));
        h.site->locked([&] { h.site->listFailure.clear(); });
        QVERIFY(h.click("firmwareRefresh"));
        QVERIFY(waitFor([&] { return h.item("version-0.3.3") != nullptr; }));
        QVERIFY(h.text("firmwareDeviceState").contains("No device"));
        QVERIFY(h.text("firmwareChanges").contains("<b>")); // plain text
        QVERIFY(!h.item("firmwareInstall"));
        QVERIFY(h.shot("no-device"));
        QVERIFY(h.click("firmwareMain"));
        QVERIFY(waitFor([&] { return h.text("firmwareListNote").contains("no version yet"); }));
        QVERIFY(h.shot("empty-channel"));
        // The two footer pages share the way back.
        QVERIFY(h.click("navSettings"));
        QVERIFY(waitFor([&] { return h.item("settingsPage") != nullptr && !h.item("firmwarePage"); }));
        QVERIFY(h.click("navFirmware"));
        QVERIFY(h.click("firmwareClose"));
        QVERIFY(waitFor([&] { return h.item("connectPage") != nullptr; }));
    }
    void anInstallationInTheShell()
    {
        AuxFixture fixture;
        FirmwareShell h;
        const auto next = nextOf(versionAt(fixture.endpoint));
        h.site->add(next, update_fixture::kS3, mainImage(next, 400'000));
        QVERIFY(h.load());
        QVERIFY(h.connectTo(fixture.endpoint) && settled(h.connection));
        QVERIFY(h.click("navDevice") && h.click("openFirmwareButton"));
        // No firmware for the aux yet.
        QVERIFY(waitFor([&] { return h.item("firmwareMainOnly") != nullptr; }, 20000));
        QVERIFY(!h.enabled("firmwareInstall"));
        QVERIFY(h.shot("needs-a-decision"));
        QVERIFY(h.click("firmwareMainOnly"));
        QVERIFY(waitFor([&] { return h.enabled("firmwareInstall"); }));
        QVERIFY(h.text("firmwareMainOnlyWarning").contains("ARM stays blocked"));
        QCOMPARE(h.text("firmwareBadge"), QString("Fits, with a note"));
        QVERIFY(h.shot("main-only"));
        h.site->locked([&] { h.site->add(next, kSimAux, imageBytes(20'000, next.c_str())); });
        QVERIFY(h.click("firmwareMainOnly") && h.click("firmwareRefresh"));
        QVERIFY(h.planned(next));
        QVERIFY(waitFor([&] { return h.item("firmwareStep3") != nullptr && h.enabled("firmwareInstall"); }));
        QVERIFY(h.shot("fits"));

        QVERIFY(h.click("firmwareInstall"));
        QVERIFY(waitFor([&] { return h.item("firmwareDialog") != nullptr; }));
        QVERIFY(!h.item("firmwareJobChooseAnother"));
        QVERIFY(h.shot("question"));
        QMetaObject::invokeMethod(h.window, "cancelOverlay"); // Esc
        QVERIFY(!h.item("firmwareDialog") && !h.firmware->installing());
        h.site->held = true;
        QVERIFY(h.click("firmwareInstall"));
        QVERIFY(h.click("firmwareJobInstall"));
        QVERIFY(waitFor([&] { return h.firmware->job()["percent"].toInt() == 25; }));
        QVERIFY(!h.window->close()); // not while it installs
        QVERIFY(!h.item("navDevice")->isEnabled());
        QVERIFY(h.shot("downloading"));
        h.site->held = false;
        QVERIFY(waitFor([&] { return h.firmware->job()["progressLabel"].toString() == "Writing"; }, 20000));
        QVERIFY(!h.item("linkLostOverlay") && !h.item("reconnectOverlay") && !h.item("connectPage"));
        QVERIFY(!h.window->close());
        QVERIFY(h.shot("writing"));
        QVERIFY(h.ended());
        QVERIFY2(h.title().startsWith("Installed"), qPrintable(h.told()));
        QVERIFY(waitFor([&] { return h.connection.ready() && h.device() == "ready"; }, 20000));
        QVERIFY(h.shot("installed"));
        QVERIFY(h.click("firmwareJobClose"));
        QVERIFY(waitFor([&] { return h.item("firmwareDialog") == nullptr; }));
        QVERIFY(h.shot("up-to-date"));
    }
    // Each way in which nothing, or not everything, is installed.
    void installationsThatEndEarly()
    {
        auto fixture = std::make_unique<Fixture>();
        FirmwareShell h;
        QVERIFY(h.load());
        const auto next = h.prepare(fixture->endpoint, 900'000);
        QVERIFY(!next.empty());
        QVERIFY(h.click("navFirmware"));
        h.site->held = true;
        h.firmware->install();
        QVERIFY(waitFor([&] { return h.firmware->job()["percent"].toInt() == 25; }));
        // The window still has the link, and with it DISARM.
        QVERIFY(h.connection.reason() != disarmReasonText(1));
        QVERIFY(h.enabled("disarmButton") && h.click("disarmButton"));
        QVERIFY(waitFor([&] { return h.connection.reason() == disarmReasonText(1); }));
        QVERIFY(h.firmware->installing());
        h.firmware->abort();
        QVERIFY(h.ended());
        QCOMPARE(h.title(), QString("Cancelled"));
        QVERIFY(h.shot("cancelled"));
        QVERIFY(h.click("firmwareJobClose"));

        h.site->held = false;
        h.connection.setReconnectWindow(1500);
        QVERIFY(h.planned(next));
        h.firmware->install();
        QVERIFY(h.writes());
        fixture.reset();
        QVERIFY(h.ended());
        QCOMPARE(h.title(), QString("Installation failed"));
        QVERIFY(h.shot("failed"));
    }
    void versionsThatDoNotFit()
    {
        Fixture fixture;
        FirmwareShell h;
        QVERIFY(h.load());
        h.site->add("0.3.0", update_fixture::kS3, mainImage("0.3.0"));
        h.site->add("0.3.1", update_fixture::kS3, mainImage("0.3.1"));
        auto &versions = h.site->lists[up::Channel::Release].versions;
        versions[0].withdrawn = "Motors start at full speed.";
        versions[1].packages[0].record->speaks.core = update_fixture::kOlderCore;
        const auto next = h.prepare(fixture.endpoint);
        QVERIFY(!next.empty());
        QVERIFY(h.click("navFirmware"));
        QVERIFY(h.click("version-0.3.1"));
        QVERIFY(waitFor([&] { return h.text("firmwareBadge") == "Withdrawn"; }));
        QVERIFY(h.shot("withdrawn"));
        QVERIFY(h.click("version-0.3.0"));
        QVERIFY(waitFor([&] { return h.text("firmwareBadge") == "Doesn't fit"; }));
        QVERIFY(!h.enabled("firmwareInstall"));
        QVERIFY(h.shot("refused"));
    }
    void aLatchedFault()
    {
        Fixture fixture;
        FirmwareShell h;
        h.site->add("0.3.3", update_fixture::kS3, mainImage("0.3.3"));
        QVERIFY(h.load());
        QVERIFY(h.connectTo(fixture.endpoint));
        h.connection.arm();
        QVERIFY(waitFor([&] { return h.connection.armState() == 1; }));
        fixture.command("fault");
        QVERIFY(waitFor([&] { return h.connection.armState() == 2; }));
        QVERIFY(h.connection.handOverBlocked().contains("fault"));
        QVERIFY(!h.connection.prepareHandOver());
        QVERIFY(h.click("navFirmware"));
        QVERIFY(waitFor([&] { return h.text("firmwareDeviceState").contains("fault is latched"); }));
        QVERIFY(h.shot("fault"));
        fixture.command("fault-clear");
        QVERIFY(waitFor([&] { return h.connection.ackEnabled(); }));
        h.connection.acknowledge();
        QVERIFY(waitFor([&] { return h.device() == "ready"; }, 20000));
    }
    void anOlderDeviceThatDoesNotAnswer()
    {
        Mismatch h;
        QVERIFY(h.refused());
        h.fixture.command("stall");
        QVERIFY(h.click("mismatchUpdate"));
        QVERIFY(waitFor([&] { return h.device() == "reading"; }));
        QVERIFY(h.shot("reading"));
        // Nothing else opens the port meanwhile, and Connect says so.
        QVERIFY(h.click("firmwareClose"));
        QVERIFY(waitFor([&] { return h.item("connectPage") != nullptr; }));
        h.item("connectPage")->setProperty("tab", 1);
        QVERIFY(waitFor([&] { return h.item("connectButton") != nullptr; }));
        QVERIFY(h.connection.handingOver() && !h.enabled("connectButton"));
        QVERIFY(waitFor([&] { return h.device() == "failed"; }, 30000));
        QVERIFY(waitFor([&] { return h.enabled("connectButton"); }));
        QVERIFY(h.click("navFirmware"));
        QVERIFY(waitFor([&] { return h.device() == "failed" && h.item("firmwareReadAgain") != nullptr; }, 30000));
        QVERIFY(h.shot("not-read"));
        h.fixture.command("resume");
        QVERIFY(h.click("firmwareReadAgain"));
        QVERIFY(waitFor([&] { return h.device() == "ready"; }, 20000));
    }
    void fromTheMismatch()
    {
        Mismatch h;
        const auto next = nextOf(appVersion().toStdString());
        h.site->add(next, update_fixture::kS3, mainImage(next));
        QVERIFY(h.refused());
        QVERIFY(h.shot("mismatch"));
        QVERIFY(h.click("mismatchUpdate"));
        QVERIFY(h.planned(next));
        QVERIFY(!h.item("firmwareBackup"));
        QVERIFY(h.shot("older-device"));
        h.firmware->install();
        QVERIFY(h.ended());
        QVERIFY2(h.title().startsWith("Installed"), qPrintable(h.told()));
    }
    void keptInTheDialog()
    {
        LostConfiguration h;
        QVERIFY(h.install());
        QVERIFY(waitFor([&] { return h.enabled("firmwareKeep"); }, 20000));
        QVERIFY(h.item("firmwareGoBack"));
        QVERIFY(h.shot("held-back"));
        QVERIFY(h.click("firmwareKeep"));
        QVERIFY(waitFor([&] { return h.item("firmwareAssign") != nullptr; }));
        QVERIFY(h.shot("kept"));
        QVERIFY(h.click("firmwareAssign"));
        QVERIFY(waitFor([&] { return h.window->property("page").toInt() == 1 && h.item("firmwareDialog") == nullptr; }));
    }
    void heldBackWithoutALink()
    {
        LostConfiguration h;
        QVERIFY(h.install());
        QVERIFY(waitFor([&] { return h.enabled("firmwareKeep"); }, 20000));
        h.fixture.process.kill();
        QVERIFY(waitFor([&] { return h.connection.linkLost(); }, 20000));
        QVERIFY(!h.enabled("firmwareKeep") && !h.enabled("firmwareGoBack"));
        QVERIFY(h.firmware->job()["confirmBlocked"].toString().contains("connection was lost"));
        h.firmware->goBack();
        QVERIFY(h.firmware->job()["heldBack"].toBool());
        QVERIFY(h.click("firmwareJobClose"));
        QVERIFY(waitFor([&] { return h.item("linkLostOverlay") != nullptr; }));
    }
    void afterTheDialogIsClosed()
    {
        LostConfiguration h;
        QVERIFY(h.install());
        QVERIFY(h.firmware->job()["heldBack"].toBool());
        h.firmware->closeJob();
        QVERIFY(waitFor([&] { return h.enabled("firmwarePageKeep"); }, 20000));
        QVERIFY(h.shot("unconfirmed"));
        QVERIFY(h.click("firmwarePageKeep"));
        QVERIFY(waitFor([&] { return !h.item("firmwareUnconfirmed"); }));
    }
};

QTEST_MAIN(FirmwareTests)
#include "test_firmware_page.moc"
