// Restoring a configuration backup: what differs, what it refuses, and the dialog in the shell, on vdev.
// DRIVELINK_TEST_SHOTS=<folder> keeps a picture of each state.
#include "config_restore.hpp"
#include "drivelink/update/backup.hpp"
#include "firmware_fixture.hpp"

using namespace drivelink;
using namespace drivelink::gui;
using namespace drivelink::gui::test;

namespace {
constexpr uint8_t kMock = 112; // actuator.mock

// The file that an installation makes of this device.
QString backupOf(const QString &endpoint, const QTemporaryDir &dir, const QString &name = "bench.yaml")
{
    Session session(endpoint.toStdString());
    Client client(session);
    const auto path = dir.filePath(name);
    up::writeBackup(path.toStdU16String(), up::readConfiguration(client));
    return path;
}
// The device gets another name, another watchdog and one more instance after its backup.
void change(Client &c)
{
    c.setName("changed");
    setParams(c, {{{0, 0, defs::system::kWatchdogMs}, 800}});
    c.add(kMock, "extra", 0);
    c.system(5);
}
QString edited(const QTemporaryDir &dir, const QString &path, const QByteArray &from, const QByteArray &to)
{
    auto text = readFile(path);
    if (!text.contains(from)) {
        qFatal("the backup has no %s", from.constData());
    }
    const auto made = dir.filePath("edited.yaml");
    writeFile(made, text.replace(from, to));
    return made;
}

struct Restoring {
    QTemporaryDir dir;
    LocalConnection connection;
    ConfigRestore restore{connection};
    Restoring() { connection.setSettingsPath(dir.filePath("gui.ini")); }
    bool connectTo(const QString &endpoint)
    {
        connection.connectTo(endpoint);
        return waitFor([&] { return connection.armEnabled() && restore.blocked().isEmpty(); }, 20000);
    }
    QString state() const { return restore.view()["state"].toString(); }
    bool reviews(const QString &path)
    {
        restore.choose(path);
        return waitFor([&] { return state() == "review"; });
    }
    bool ended() const { return waitFor([&] { return state() == "ended"; }, 20000); }
    QStringList titles() const
    {
        QStringList all;
        for (const auto &row : restore.view()["rows"].toList()) {
            all << row.toMap()["title"].toString();
        }
        return all;
    }
    QString problems() const { return restore.view()["problems"].toStringList().join("; "); }
    QString told() const { return restore.view()["headline"].toString() + " / " + restore.view()["explanation"].toString(); }
};
} // namespace

class RestoreTests : public QObject {
    Q_OBJECT
private slots:
    void differences()
    {
        ConfigDiff diff;
        diff.name = std::pair{std::string("now"), std::string("then")};
        diff.system = {{"watchdog_ms", ConfigScalar(uint64_t(800)), ConfigScalar(uint64_t(200))}};
        ConfigLayoutChange added;
        added.action = ConfigLayoutAction::Add;
        added.label = "left";
        added.after_type = "actuator.mock";
        added.after_loop = "control";
        auto removed = added;
        removed.action = ConfigLayoutAction::Remove;
        std::swap(removed.before_type, removed.after_type);
        std::swap(removed.before_loop, removed.after_loop);
        removed.params = {{"gain", ConfigScalar(1.5), std::nullopt}};
        diff.instances = {added, removed};
        const auto rows = differenceRows(diff);
        QCOMPARE(rows.size(), 4);
        const auto param = rows[1].toMap()["params"].toList()[0].toMap();
        QCOMPARE(param["from"].toString() + ">" + param["to"].toString(), QString("800>200"));
        QCOMPARE(rows[2].toMap()["action"].toString(), QString("add"));
        QCOMPARE(rows[2].toMap()["detail"].toString(), QString("actuator.mock in control"));
        QCOMPARE(rows[3].toMap()["action"].toString(), QString("remove"));
        QVERIFY(rows[3].toMap()["params"].toList().isEmpty());
    }
    void outcomes()
    {
        ConfigApplyResult result;
        result.failed_stage = ConfigApplyStage::Preflight;
        result.error = Error(ErrorKind::Rejected, "the configuration changed since it was read");
        auto view = restoreOutcome(result);
        QVERIFY(view["headline"].toString().startsWith("Nothing was restored"));
        result.completed_operations = 2;
        result.rollback = ConfigRollbackState::Restored;
        QVERIFY(restoreOutcome(result)["headline"].toString().startsWith("Nothing was restored"));
        result.warnings = {"Reboot before editing again"}; // what the library knows beyond it
        QVERIFY(restoreOutcome(result)["explanation"].toString().contains("Reboot before editing again"));
        result.rollback = ConfigRollbackState::Failed;
        QVERIFY(restoreOutcome(result)["explanation"].toString().contains("restart of the device drops them"));
        result.error->outcome_unknown = true;
        view = restoreOutcome(result);
        QVERIFY(view["headline"].toString().contains("isn't known"));
        QVERIFY(view["explanation"].toString().contains("Nothing is sent again"));
    }
    void thisDevice()
    {
        Fixture fixture;
        Restoring r;
        const auto path = backupOf(fixture.endpoint, r.dir);
        fixture.configure(change);
        QVERIFY(r.connectTo(fixture.endpoint));
        const auto name = r.connection.deviceName();
        QVERIFY2(r.reviews(path), qPrintable(r.state()));
        QVERIFY2(r.problems().isEmpty(), qPrintable(r.problems()));
        QCOMPARE(r.titles(), (QStringList{"Device name", "Device settings", "extra"}));
        QVERIFY(r.restore.view()["other"].toString().isEmpty());
        QVERIFY(r.restore.view()["restart"].toBool());
        QVERIFY(!r.connection.unsaved()); // nothing was written yet
        QCOMPARE(r.connection.deviceName(), name);

        // What the device changes meanwhile is compared again.
        r.connection.rename("between");
        QVERIFY(waitFor([&] { return r.restore.view()["rows"].toList()[0].toMap()["params"].toList()[0].toMap()["from"] == "between"; }));
        r.restore.restore(false); // refused: unsaved changes
        QCOMPARE(r.state(), QString("review"));
        r.connection.save();
        QVERIFY(waitFor([&] { return r.restore.blocked().isEmpty(); }, 20000));

        r.restore.restore(false);
        QVERIFY(r.state() == "restoring" && !r.connection.armEnabled() && !r.connection.handOverBlocked().isEmpty());
        r.restore.close(); // not while it writes
        QVERIFY(r.ended());
        QVERIFY2(r.told().startsWith("The configuration is restored and saved."), qPrintable(r.told()));
        QVERIFY(r.restore.view()["restart"].toBool());
        QVERIFY(waitFor([&] { return r.connection.pendingReboot() && !r.connection.unsaved() && !r.connection.configBusy(); }, 20000));
        QVERIFY(fixture.stats().contains("reboots 1\n")); // of its preparation: the user restarts it
        r.restore.close();
        QVERIFY(r.state().isEmpty());
        r.connection.reboot();
        QVERIFY(waitFor([&] { return r.connection.armEnabled() && !r.connection.pendingReboot(); }, 30000));
        // Nothing is left to restore.
        QVERIFY(r.reviews(path));
        QVERIFY2(r.titles().isEmpty() && r.problems().isEmpty(), qPrintable(r.titles().join("; ") + r.problems()));
        r.restore.restore(false);
        QCOMPARE(r.state(), QString("review"));
    }
    void anotherDevice()
    {
        Fixture fixture;
        Restoring r;
        auto path = backupOf(fixture.endpoint, r.dir);
        QVERIFY(r.connectTo(fixture.endpoint));
        path = edited(r.dir, path, r.connection.deviceId().toUtf8(), "02aabbccddee");
        r.connection.rename("changed");
        QVERIFY(waitFor([&] { return r.connection.unsaved() && !r.connection.configBusy(); }));
        r.connection.save();
        QVERIFY(waitFor([&] { return !r.connection.unsaved() && r.connection.deviceName() == "changed" && r.restore.blocked().isEmpty(); }, 20000));
        QVERIFY(r.reviews(path));
        QVERIFY2(r.problems().isEmpty(), qPrintable(r.problems()));
        QVERIFY(r.restore.view()["other"].toString().contains("another device"));
        r.restore.restore(false);
        QCOMPARE(r.state(), QString("review"));
        r.restore.restore(true);
        QVERIFY(r.ended());
        QVERIFY2(r.restore.view()["tone"] == "ok", qPrintable(r.told()));
        QVERIFY(waitFor([&] { return r.connection.deviceName() != "changed"; }));
    }
    void filesThatCannotBeUsed()
    {
        Fixture fixture;
        Restoring r;
        const auto path = backupOf(fixture.endpoint, r.dir);
        r.restore.choose(path); // no device
        QVERIFY(r.state().isEmpty() && !r.restore.blocked().isEmpty());
        QVERIFY(r.connectTo(fixture.endpoint));
        const auto broken = r.dir.filePath("broken.yaml");
        QVERIFY(writeFile(broken, "schema: [1\n"));
        for (const auto &file : {r.dir.filePath("missing.yaml"), QStringLiteral("https://example.com/x.yaml"), broken,
                                 edited(r.dir, path, "watchdog_ms", "no_such_setting")}) {
            QVERIFY(r.reviews(file));
            QVERIFY2(!r.problems().isEmpty() && !r.restore.view().contains("rows"), qPrintable(file));
            r.restore.restore(true);
            QCOMPARE(r.state(), QString("review"));
        }
        QVERIFY2(r.problems().contains("no_such_setting"), qPrintable(r.problems()));
        QVERIFY(!r.connection.unsaved());
    }
    void whenItIsBlocked()
    {
        Fixture fixture;
        Restoring r;
        const auto path = backupOf(fixture.endpoint, r.dir);
        QVERIFY(r.connectTo(fixture.endpoint));
        r.connection.rename("changed");
        QVERIFY(waitFor([&] { return r.restore.blocked().contains("unsaved") && !r.connection.configBusy(); }, 20000));
        r.restore.choose(path);
        QVERIFY(r.state().isEmpty());
        r.connection.save();
        QVERIFY(waitFor([&] { return r.restore.blocked().isEmpty(); }, 20000));
        QVERIFY(r.reviews(path));
        // Armed, and then in a fault, after the differences are shown.
        QVERIFY(armAndWait(r.connection));
        QVERIFY(waitFor([&] { return r.restore.blocked().contains("armed"); }));
        r.restore.restore(false);
        QCOMPARE(r.state(), QString("review"));
        fixture.command("fault");
        QVERIFY(waitFor([&] { return r.restore.blocked().contains("fault"); }));
        r.restore.restore(false);
        QCOMPARE(r.state(), QString("review"));
        QCOMPARE(r.connection.deviceName(), QString("changed"));
    }
    void aLostDevice()
    {
        auto fixture = std::make_unique<Fixture>();
        Restoring r;
        const auto path = backupOf(fixture->endpoint, r.dir);
        fixture->configure(change);
        r.connection.setReconnectWindow(1500);
        QVERIFY(r.connectTo(fixture->endpoint));
        // Before the yes: nothing was written.
        QVERIFY(r.reviews(path));
        r.connection.disconnectDevice();
        QVERIFY(r.ended());
        QVERIFY2(r.told().contains("Nothing was restored"), qPrintable(r.told()));
        r.restore.close();
        // A change that isn't answered: nothing is sent again.
        QVERIFY(waitFor([&] { return !r.connection.closing(); }));
        QVERIFY(r.connectTo(fixture->endpoint));
        QVERIFY(r.reviews(path));
        fixture->command("drop-set-reply 1");
        r.restore.restore(false);
        QVERIFY(r.ended());
        QVERIFY2(r.told().contains("isn't known"), qPrintable(r.told()));
        r.restore.close();
        // The link goes while it writes.
        QVERIFY(waitFor([&] { return r.connection.ready() && r.connection.unsaved() && !r.connection.configBusy(); }, 20000));
        r.connection.discardPending();
        QVERIFY(waitFor([&] { return !r.connection.pendingReboot() && !r.connection.configBusy(); }, 20000));
        r.connection.revert();
        QVERIFY2(waitFor([&] { return r.restore.blocked().isEmpty(); }, 5000), qPrintable(r.restore.blocked() + r.connection.lastError()["text"].toString()));
        QVERIFY(r.reviews(path));
        fixture->command("slow 300");
        r.restore.restore(false);
        QTest::qWait(500);
        QCOMPARE(r.state(), QString("restoring"));
        fixture.reset();
        QVERIFY(r.ended());
        QCOMPARE(r.restore.view()["tone"].toString(), QString("fault"));
        QVERIFY(!r.restore.view()["restart"].toBool());
    }

    // --- The shell --------------------------------------------------------------------

    void theDialog()
    {
        Fixture fixture;
        FirmwareShell h;
        const auto path = backupOf(fixture.endpoint, h.dir);
        fixture.configure(change);
        QVERIFY(h.load());
        QVERIFY(h.click("navFirmware"));
        QVERIFY(h.connectTo(fixture.endpoint));
        auto &picker = *shellPicker(h.window);
        QVERIFY(waitFor([&] { return h.enabled("firmwareRestore"); }, 20000));
        QVERIFY(opensPicker(h.window, "firmwareRestore"));
        QVERIFY(pickerBlocksArm(h.window, h.connection));
        QVERIFY(pickFile(picker, path));
        QVERIFY(waitFor([&] { return h.enabled("restoreAccept"); }));
        QVERIFY(h.window->property("modalOpen").toBool());
        QVERIFY(h.item("restoreEntry2") && !h.item("restoreOther"));
        QVERIFY(h.shot("restore-review"));
        QMetaObject::invokeMethod(h.window, "cancelOverlay"); // Esc
        QVERIFY(waitFor([&] { return h.item("restoreDialog") == nullptr; }));
        QVERIFY(!h.connection.unsaved());

        // Of another device: only with its own yes, which is about this file.
        auto other = edited(h.dir, path, h.connection.deviceId().toUtf8(), "02aabbccddee");
        const auto asks = [&] {
            return opensPicker(h.window, "firmwareRestore") && pickFile(picker, other) && waitFor([&] { return h.item("restoreOther") != nullptr; }) &&
                   !h.enabled("restoreAccept");
        };
        QVERIFY(asks());
        QVERIFY(h.shot("restore-other-device"));
        QVERIFY(h.click("restoreOtherDevice"));
        QVERIFY(waitFor([&] { return h.enabled("restoreAccept"); }));
        QVERIFY(h.click("restoreClose"));
        QVERIFY(asks());
        QVERIFY(h.click("restoreClose"));

        // Not a configuration.
        QVERIFY(writeFile(h.dir.filePath("broken.yaml"), "schema: [1\n"));
        QVERIFY(opensPicker(h.window, "firmwareRestore") && pickFile(picker, h.dir.filePath("broken.yaml")));
        QVERIFY(waitFor([&] { return !h.text("restoreProblem").isEmpty(); }));
        QVERIFY(!h.item("restoreAccept"));
        QVERIFY(h.shot("restore-unreadable"));
        QVERIFY(h.click("restoreClose"));

        QVERIFY(opensPicker(h.window, "firmwareRestore") && pickFile(picker, path));
        fixture.command("slow 100");
        QVERIFY(h.click("restoreAccept"));
        QVERIFY(h.text("restoreTitle").startsWith("Restoring"));
        QVERIFY(h.shot("restore-writing"));
        QMetaObject::invokeMethod(h.window, "cancelOverlay");
        QVERIFY(h.item("restoreDialog")); // until it ends
        // Nor do the window and the link go meanwhile.
        QVERIFY(!h.window->close());
        QMetaObject::invokeMethod(h.window, "requestDisconnect", Q_ARG(QVariant, false), Q_ARG(QVariant, true));
        h.connection.disconnectDevice();
        QVERIFY(h.connection.linked() && !h.connection.closing() && h.text("restoreTitle").startsWith("Restoring"));
        fixture.command("slow 0");
        QVERIFY(waitFor([&] { return h.item("restoreHeadline") != nullptr; }, 30000));
        QVERIFY2(h.text("restoreHeadline").contains("restored and saved"), qPrintable(h.text("restoreHeadline") + h.text("restoreExplanation")));
        QVERIFY(waitFor([&] { return h.enabled("restoreRestart"); }, 20000));
        QVERIFY(h.shot("restore-restored"));
        QVERIFY(h.click("restoreRestart"));
        QVERIFY(waitFor([&] { return h.item("restoreDialog") == nullptr; }));
        QVERIFY(waitFor([&] { return fixture.stats().contains("reboots 2\n"); }));
        QVERIFY(waitFor([&] { return h.connection.armEnabled() && !h.connection.pendingReboot(); }, 30000));
        h.connection.dismissRebootNotice();
        QVERIFY(waitFor([&] { return h.enabled("firmwareRestore"); }));
        QVERIFY(opensPicker(h.window, "firmwareRestore") && pickFile(picker, path));
        QVERIFY(waitFor([&] { return h.item("restoreSame") != nullptr; }));
        QVERIFY(!h.item("restoreAccept"));
        QVERIFY(h.shot("restore-same"));
    }
    void aFailureInTheDialog()
    {
        auto fixture = std::make_unique<Fixture>();
        FirmwareShell h;
        const auto path = backupOf(fixture->endpoint, h.dir);
        fixture->configure(change);
        QVERIFY(h.load());
        QVERIFY(h.click("navFirmware"));
        QVERIFY(h.connectTo(fixture->endpoint));
        QVERIFY(waitFor([&] { return h.enabled("firmwareRestore"); }, 20000));
        h.firmware->restore()->choose(path);
        QVERIFY(waitFor([&] { return h.enabled("restoreAccept"); }));
        fixture->command("drop-set-reply 1");
        QVERIFY(h.click("restoreAccept"));
        QVERIFY(waitFor([&] { return h.text("restoreHeadline").contains("isn't known"); }, 20000));
        QVERIFY(h.shot("restore-unknown"));
        fixture.reset();
        QVERIFY(waitFor([&] { return h.connection.linkLost(); }, 20000));
        QVERIFY(h.click("restoreClose"));
        QVERIFY(waitFor([&] { return h.item("linkLostOverlay") != nullptr; }, 20000));
    }
};

QTEST_MAIN(RestoreTests)
#include "test_restore.moc"
