// The Firmware page: what it says about versions and installations, the link that the window gives away for one, and
// whole installations on vdev. Planning and installing are host/update's; only the list and the downloads are replaced.
// DRIVELINK_TEST_SHOTS=<folder> keeps a picture of each state.
#include "firmware_fixture.hpp"
#include <QSettings>
#include <QSignalSpy>

using namespace drivelink;
using namespace drivelink::gui;
using namespace drivelink::gui::test;

namespace {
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

// The shell after an installation that lost the device's configuration.
struct LostConfiguration : FirmwareShell {
    Losing fixture;
    bool install()
    {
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
        Losing fixture;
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
    void aBuildOfTheSameVersion_data()
    {
        aLostConfiguration_data();
    }
    // Kept or left is told by the build: a file can have the version that runs.
    void aBuildOfTheSameVersion()
    {
        QFETCH(const bool, keep);
        Losing fixture;
        Rig rig;
        QVERIFY(rig.showsFiles(fixture.endpoint, false));
        auto &page = *rig.firmware;
        const auto info = rig.connection.snapshot()->info;
        const auto same = info.firmware_version.substr(0, info.firmware_version.find('-'));
        page.chooseFile(kMainFile, rig.site->addFile("main.zip", update_fixture::kS3, same, mainImage(same)));
        QVERIFY(waitFor([&] { return page.blocked().contains("trust"); }));
        page.setTrusted(true);
        page.install();
        QVERIFY(rig.ended());
        QVERIFY2(page.job()["heldBack"].toBool(), qPrintable(rig.told()));
        QVERIFY(waitFor([&] { return page.job()["confirmBlocked"].toString().isEmpty(); }, 20000));
        QCOMPARE(rig.connection.snapshot()->info.firmware_version, info.firmware_version);
        QVERIFY(rig.connection.snapshot()->info.build_id != info.build_id);
        if (keep) {
            page.keep();
            QVERIFY(waitFor([&] { return !rig.connection.otaStatus()->pending_confirm; }));
            QVERIFY(waitFor([&] { return page.job()["canComplete"].toBool(); }));
            QVERIFY(!rig.connection.firmware()["lastUpdate"].toString().contains("rolled back"));
        } else {
            rig.connection.reboot(); // not kept, so it goes back by itself
            QVERIFY(waitFor([&] { return rig.title().contains("went back"); }, 30000));
            QVERIFY(rig.connection.firmware()["lastUpdate"].toString().contains("rolled back"));
        }
    }
    // --- Files of this computer -------------------------------------------------------

    void files_data()
    {
        QTest::addColumn<bool>("h723");
        QTest::addColumn<bool>("main");
        QTest::addColumn<bool>("aux");
        QTest::newRow("the main alone") << false << true << false;
        QTest::newRow("the aux alone") << false << false << true;
        QTest::newRow("both") << false << true << true;
        QTest::newRow("the other main and its aux") << true << true << true;
        QTest::newRow("the aux of the other main") << true << false << true;
    }
    void theMainAloneIsAboutItsFiles()
    {
        AuxFixture fixture;
        Rig rig;
        QVERIFY(rig.showsFiles(fixture.endpoint));
        auto &page = *rig.firmware;
        const auto next = nextOf(fixture.version);
        page.chooseFile(kMainFile, rig.site->addFile("main.zip", update_fixture::kS3, next, mainImage(next)));
        QVERIFY(waitFor([&] { return page.plan()["canLeaveAuxes"].toBool(); }));
        page.setMainOnly(true);
        QVERIFY(page.mainOnly());
        page.chooseFile(fixture.link, rig.site->addFile("aux.zip", kSimAux, next, imageBytes(20'000, next.c_str())));
        QVERIFY(!page.mainOnly());
    }
    void files()
    {
        QFETCH(const bool, h723);
        QFETCH(const bool, main);
        QFETCH(const bool, aux);
        AuxFixture fixture({}, h723 ? "weact_mini_stm32h723" : nullptr);
        Rig rig;
        QVERIFY(rig.showsFiles(fixture.endpoint));
        auto &page = *rig.firmware;
        const auto info = rig.connection.snapshot()->info;
        const auto next = nextOf(info.firmware_version);
        QCOMPARE(page.channel(), QString("files"));
        QCOMPARE(page.files().size(), 2);
        QVERIFY(!page.blocked().isEmpty());
        // An aux alone fits only with the version of its main.
        const auto auxVersion = main ? next : fixture.version;
        if (main) {
            page.chooseFile(kMainFile, h723 ? rig.site->addFile("main.zip", update_fixture::kH723, next,
                                                                h723OtaFixture(info.platform.board_id, info.platform.hwcaps_hash, 60'000, 11, next))
                                            : rig.site->addFile("main.zip", update_fixture::kS3, next, mainImage(next)));
        }
        if (aux) {
            page.chooseFile(fixture.link, rig.site->addFile("aux.zip", kSimAux, auxVersion, imageBytes(20'000, auxVersion.c_str(), "sim_spi", kSimMcu, kSimSpiBoard, 9)));
        }
        if (main && !aux) { // which leaves an aux of another version: the user's to decide, as with a version
            QVERIFY(waitFor([&] { return page.plan()["canLeaveAuxes"].toBool(); }));
            page.setMainOnly(true);
        }
        QVERIFY2(waitFor([&] { return page.blocked().contains("trust"); }), qPrintable(page.blocked() + page.plan()["error"].toString()));
        page.install(); // not without the yes to the source
        QVERIFY(!page.installing());
        page.setTrusted(true);
        QVERIFY2(page.blocked().isEmpty(), qPrintable(page.blocked()));
        QCOMPARE(page.plan()["items"].toList().size(), int(main) + int(aux));
        page.install();
        QVERIFY(rig.ended());
        QVERIFY2(rig.title().startsWith("Installed"), qPrintable(rig.told()));
        QCOMPARE(rig.site->backups(), 1);
        QVERIFY(waitFor([&] { return rig.connection.ready() && rig.device() == "ready"; }, 20000));
        QCOMPARE(rig.connection.snapshot()->info.firmware_version.starts_with(next), main);
        QCOMPARE(page.device()["boards"].toList()[1].toMap()["version"].toString().toStdString(), aux ? auxVersion : fixture.version);
        // Installed: the next installation asks again.
        QVERIFY(!page.trusted());
    }
    void filesThatCannotBeUsed()
    {
        AuxFixture fixture;
        Rig rig;
        QVERIFY(rig.showsFiles(fixture.endpoint));
        auto &page = *rig.firmware;
        const auto row = [&](int i) { return page.files()[i].toMap(); };
        const auto read = [&](int i) { return waitFor([&] { return row(i)["state"] == "ready" || row(i)["state"] == "failed"; }); };
        const auto next = nextOf(fixture.version);

        // Not firmware, not a file, and gone.
        const auto text = rig.site->folder.filePath("notes.bin");
        QVERIFY(writeFile(text));
        for (const auto &path : {text, QStringLiteral("https://example.com/x.bin"), rig.site->folder.filePath("missing.zip")}) {
            page.chooseFile(kMainFile, path);
            QVERIFY(read(0));
            QCOMPARE(row(0)["state"].toString(), QString("failed"));
            QVERIFY(!row(0)["error"].toString().isEmpty());
            QVERIFY2(page.blocked().contains("another file"), qPrintable(page.blocked()));
        }
        page.removeFile(kMainFile);
        QVERIFY(row(0)["state"].toString().isEmpty());

        // Of the other main, and of the aux for the main.
        for (const auto &path : {rig.site->addFile("h723.zip", update_fixture::kH723, next, mainImage(next)),
                                 rig.site->addFile("aux.zip", kSimAux, next, imageBytes(3000, next.c_str()))}) {
            page.chooseFile(kMainFile, path);
            QVERIFY(read(0));
            page.setTrusted(true);
            QVERIFY(!page.blocked().isEmpty() && !page.blocked().contains("trust"));
            page.install();
            QVERIFY(!page.installing());
        }
        // The yes was about the files of before.
        page.chooseFile(kMainFile, rig.site->addFile("main.zip", update_fixture::kS3, next, mainImage(next)));
        QVERIFY(read(0) && !page.trusted());
        page.chooseFile(9, text); // no such aux
        QCOMPARE(page.files().size(), 2);
    }
    void aFileIsForOneDevice()
    {
        auto fixture = std::make_unique<Fixture>();
        Rig rig;
        const auto next = nextOf(versionAt(fixture->endpoint));
        QVERIFY(rig.showsFiles(fixture->endpoint, false));
        auto &page = *rig.firmware;
        const auto first = rig.site->addFile("first.zip", update_fixture::kS3, next, mainImage(next));
        const auto second = rig.site->addFile("second.zip", update_fixture::kS3, next, mainImage(next));
        const auto state = [&] { return page.files().isEmpty() ? QString("none") : page.files()[0].toMap()["state"].toString(); };
        const auto name = [&] { return page.files().isEmpty() ? QString() : page.files()[0].toMap()["name"].toString(); };

        const auto hangs = [&](BlockedIo &drive) { // while it reads the first file
            rig.site->slowDrive = &drive;
            page.chooseFile(kMainFile, first);
            const bool started = waitFor([&] { return drive.started(); });
            rig.site->slowDrive = nullptr;
            return started;
        };

        // A drive that hangs: another file can be chosen, and only that one counts.
        BlockedIo slow;
        QVERIFY(hangs(slow));
        QCOMPARE(state(), QString("reading"));
        QVERIFY(page.blocked().contains("is read"));
        page.chooseFile(kMainFile, second);
        QVERIFY(waitFor([&] { return state() == "ready"; }));
        slow.unblock();
        QTest::qWait(100);
        QCOMPARE(name(), QString("second.zip"));

        // Armed meanwhile: it is read, and not installed.
        BlockedIo whileArmed;
        QVERIFY(hangs(whileArmed));
        QVERIFY(armAndWait(rig.connection));
        whileArmed.unblock();
        QVERIFY(waitFor([&] { return state() == "ready"; }));
        page.setTrusted(true);
        QVERIFY2(page.blocked().contains("armed"), qPrintable(page.blocked()));
        page.install();
        QVERIFY(!page.installing());
        rig.connection.disarm();
        QVERIFY(waitFor([&] { return page.blocked().isEmpty(); }, 20000));

        // Another device while it is read: the file was for the one before.
        BlockedIo whileGone;
        QVERIFY(hangs(whileGone));
        rig.connection.disconnectDevice();
        QVERIFY(waitFor([&] { return !rig.connection.linked() && !rig.connection.closing(); }));
        fixture = std::make_unique<Fixture>(false, false, false, 0, nullptr, "weact_mini_stm32h723");
        QVERIFY(rig.connectTo(fixture->endpoint));
        QVERIFY(waitFor([&] { return rig.device() == "ready"; }, 20000));
        whileGone.unblock();
        QTest::qWait(100);
        QVERIFY2(state().isEmpty(), qPrintable(state()));
        QVERIFY(!page.trusted());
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
    // Firmware installs in a fault, with a note: it can be the way out of one.
    void aLatchedFault_data()
    {
        QTest::addColumn<bool>("file");
        QTest::newRow("a version") << false;
        QTest::newRow("a file") << true;
    }
    void anAuxInALatchedFault()
    {
        AuxFixture fixture;
        Rig rig;
        QVERIFY(rig.showsFiles(fixture.endpoint));
        auto &page = *rig.firmware;
        page.chooseFile(fixture.link, rig.site->addFile("aux.zip", kSimAux, fixture.version, imageBytes(20'000, fixture.version.c_str())));
        QVERIFY(waitFor([&] { return page.blocked().contains("trust"); }));
        page.setTrusted(true);
        QVERIFY(armAndWait(rig.connection));
        fixture.command("fault");
        QVERIFY(waitFor([&] { return rig.connection.armState() == 2; }));
        QVERIFY2(waitFor([&] { return page.blocked().isEmpty(); }, 20000), qPrintable(page.blocked()));
        page.install();
        QVERIFY(rig.ended());
        QVERIFY2(rig.title().startsWith("Installed"), qPrintable(rig.told()));
        QVERIFY(waitFor([&] { return rig.connection.ready() && rig.connection.armState() == 2; }, 20000));
    }
    void aLatchedFault()
    {
        QFETCH(const bool, file);
        Fixture fixture;
        FirmwareShell h;
        QVERIFY(h.load());
        const auto next = h.prepare(fixture.endpoint);
        QVERIFY(!next.empty());
        QVERIFY(h.click("navFirmware"));
        if (file) {
            QVERIFY(h.click("firmwareFiles"));
            h.firmware->chooseFile(kMainFile, h.site->addFile("main.zip", update_fixture::kS3, next, mainImage(next)));
        }
        QVERIFY(armAndWait(h.connection));
        QVERIFY(waitFor([&] { return h.connection.handOverBlocked().contains("armed"); }));
        QVERIFY(!h.connection.prepareHandOver());
        fixture.command("fault");
        QVERIFY(waitFor([&] { return h.connection.armState() == 2; }));
        QVERIFY(h.connection.handOverBlocked().isEmpty());
        const auto noted = [&] {
            const auto findings = h.firmware->plan()["findings"].toList();
            return std::ranges::any_of(findings, [](const QVariant &finding) { return finding.toMap()["text"].toString().contains("fault"); });
        };
        QVERIFY(waitFor(noted, 20000));
        if (file) {
            QVERIFY(h.click("firmwareTrust"));
        }
        QVERIFY(waitFor([&] { return h.enabled("firmwareInstall"); }, 20000));
        QVERIFY(h.shot(file ? "fault-file" : "fault"));
        h.firmware->install();
        QVERIFY(h.ended());
        QVERIFY2(h.title().startsWith("Installed"), qPrintable(h.told()));
    }
    void filesInTheShell()
    {
        AuxFixture fixture;
        FirmwareShell h;
        auto &c = h.connection;
        QVERIFY(h.load());
        QObject::connect(&h.keys, &SafetyKeys::escapeRequested, &c, &Connection::disarm);
        h.window->show();
        QVERIFY(QTest::qWaitForWindowExposed(h.window));
        h.window->requestActivate();
        QVERIFY(h.click("navFirmware") && h.click("firmwareFiles"));
        QVERIFY(h.text("firmwareListNote").contains("Connect a device"));
        QVERIFY(!h.item("firmwareFileMain") && !h.enabled("firmwareRestore"));
        QVERIFY(h.shot("files-no-device"));
        QVERIFY(h.connectTo(fixture.endpoint) && settled(c));
        const auto aux = QStringLiteral("firmwareFile%1").arg(fixture.link).toUtf8();
        QVERIFY(waitFor([&] { return h.enabled("firmwareFileMain") && h.enabled(aux); }, 20000));
        QVERIFY(h.shot("files"));
        auto &picker = *shellPicker(h.window);

        // ARM is off just while the picker is open. Esc in it only closes it, and DISARM stays clickable.
        QVERIFY(opensPicker(h.window, "firmwareFileMain"));
        QVERIFY(pickerBlocksArm(h.window, c));
        auto disarms = fixture.disarms();
        QVERIFY(h.click("disarmButton"));
        QVERIFY(waitFor([&] { return fixture.disarms() > disarms; }));
        QVERIFY(picker.active() && waitFor([&] { return pickerBlocksArm(h.window, c); }));
        disarms = fixture.disarms();
        QVERIFY(escapeCancelsPicker(h.window));
        QVERIFY(waitFor([&] { return c.armEnabled(); }));
        QCOMPARE(fixture.disarms(), disarms);
        QVERIFY(h.item("firmwareFileMain")->hasActiveFocus());
        QVERIFY(h.firmware->files()[0].toMap()["state"].toString().isEmpty());

        // A file that can't be used, and the yes to the source of the one that can.
        const auto notes = h.site->folder.filePath("notes.bin");
        QVERIFY(writeFile(notes));
        const auto next = nextOf(fixture.version);
        const auto main = h.site->addFile("drivelink_fw.zip", update_fixture::kS3, next, mainImage(next, 400'000));
        const auto sim = h.site->addFile("left_aux.zip", kSimAux, next, imageBytes(20'000, next.c_str()));
        QVERIFY(opensPicker(h.window, "firmwareFileMain") && pickFile(picker, notes));
        QVERIFY(waitFor([&] { return !h.text("firmwareFileMainError").isEmpty(); }));
        QVERIFY(!h.item("firmwareInstall") || !h.enabled("firmwareInstall"));
        QVERIFY(h.shot("file-failed"));
        QVERIFY(h.click("firmwareFileMainRemove"));
        QVERIFY(waitFor([&] { return h.text("firmwareFileMainText") == "No file chosen"; }));
        BlockedIo slow;
        h.site->slowDrive = &slow;
        QVERIFY(opensPicker(h.window, "firmwareFileMain") && pickFile(picker, main));
        QVERIFY(waitFor([&] { return h.text("firmwareFileMainText").startsWith("Reading"); }));
        QVERIFY(h.shot("file-reading"));
        h.site->slowDrive = nullptr;
        slow.unblock();
        QVERIFY(opensPicker(h.window, aux) && pickFile(picker, sim));
        QVERIFY(waitFor([&] { return h.item("firmwareTrust") != nullptr; }));
        QVERIFY(!h.enabled("firmwareInstall"));
        QVERIFY(h.shot("files-chosen"));
        QVERIFY(h.click("firmwareTrust"));
        QVERIFY(waitFor([&] { return h.enabled("firmwareInstall"); }));
        // An armed device offers no file.
        QVERIFY(armAndWait(c));
        QVERIFY(waitFor([&] { return !h.enabled("firmwareFileMain") && !h.enabled("firmwareInstall"); }));
        QVERIFY(h.shot("files-armed"));
        QVERIFY(h.click("disarmButton"));
        QVERIFY(waitFor([&] { return c.armState() == 0 && h.enabled("firmwareInstall"); }, 20000));

        QVERIFY(h.click("firmwareInstall"));
        QVERIFY(waitFor([&] { return h.item("firmwareDialog") != nullptr; }));
        QVERIFY(h.shot("files-question"));
        h.firmware->setPauseAt(30);
        QVERIFY(h.click("firmwareJobInstall"));
        QVERIFY(waitFor([&] { return h.firmware->job()["percent"].toInt() >= 30; }, 20000));
        QVERIFY(h.shot("files-writing"));
        h.firmware->setPauseAt(-1);
        QVERIFY(h.ended());
        QVERIFY2(h.title().startsWith("Installed"), qPrintable(h.told()));
        QVERIFY(h.click("firmwareJobClose"));

        // The link is lost: the picker closes.
        QVERIFY(waitFor([&] { return h.enabled("firmwareFileMain"); }, 20000));
        QVERIFY(opensPicker(h.window, "firmwareFileMain"));
        fixture.process.kill();
        QVERIFY(waitFor([&] { return c.linkLost(); }, 20000));
        QVERIFY(waitFor([&] { return !picker.active() && h.item("linkLostOverlay") != nullptr; }));
        QVERIFY(!h.window->property("imagePickerOpen").toBool());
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
