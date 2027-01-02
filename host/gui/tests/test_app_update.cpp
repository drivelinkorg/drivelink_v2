// Updates of DriveLink itself: the settings file across versions, AppUpdater with a stand-in for host/update, and the
// card, the mark and the toast in the shell. DRIVELINK_TEST_SHOTS=<folder> keeps a picture of each state.
#include "app_settings.hpp"
#include "app_updater.hpp"
#include "drivelink/update/error.hpp"
#include "settings_file.hpp"
#include "test_support.hpp"
#include <QFile>
#include <QQmlApplicationEngine>
#include <QSettings>
#include <QSignalSpy>
#include <QtTest>
#include <atomic>
#include <mutex>

using namespace drivelink::gui;
using namespace drivelink::gui::test;
namespace up = drivelink::update;

namespace {
const QString kOwn = QStringLiteral("0.3.3-main.5+g5555555");

up::AppOffer offerOf(const std::string &version, bool older = false)
{
    up::AppOffer offer;
    offer.version = version;
    offer.published = "2027-01-01T12:00:00Z";
    offer.changelog = "- The card for updates <b>of the app</b>\n- Setups keep the version before";
    offer.files = {{"DriveLink-" + version + "-setup.exe", "https://example.org/setup.exe", 20'600'000, {}}};
    offer.older = older;
    return offer;
}

// host/update's part, without a disk or a network. Its jobs run on a thread of the updater.
struct StandIn : AppUpdates {
    mutable std::mutex mutex;
    bool here = true, others = false;
    std::optional<up::AptSource> apt; // with it, this is Ubuntu
    up::AppRun run;
    std::optional<up::AppCopy> own = up::AppCopy{"C:/DriveLink", kOwn.toStdString(), "0.3.3-main.4+g4444444", {}, false};
    std::map<up::Channel, up::AppOffer> offers;
    std::string failure; // of the next network calls
    std::string setupFailure;
    mutable std::set<std::string> cached;
    mutable QStringList calls;
    std::atomic<bool> held = false; // a download or a setup waits
    std::optional<up::AppUpdateResult> result;

    template <class F> auto locked(F f) const { const std::lock_guard lock(mutex); return f(); }
    QStringList seen() const { return locked([&] { return calls; }); }
    void fail(const std::string &text) { locked([&] { failure = text; }); }
    std::optional<up::AppOffer> offered(up::Channel channel) const
    {
        const auto found = offers.find(channel);
        return found == offers.end() ? std::nullopt : std::optional(found->second);
    }
    void needNetwork() const
    {
        if (!failure.empty()) {
            throw up::UpdateError(up::Code::Network, failure);
        }
    }

    bool supported() const override { return here; }
    bool ubuntu() const override { return apt.has_value(); }
    std::optional<up::AppCopy> copy() const override { return own; }
    std::optional<up::AppOffer> known(up::Channel channel) const override { return locked([&] { return offered(channel); }); }
    std::optional<up::AppOffer> find(up::Channel channel, const up::CancelCheck & /*cancelled*/) const override
    {
        return locked([&] {
            calls.append(QStringLiteral("find ") + up::channelName(channel));
            needNetwork();
            return offered(channel);
        });
    }
    bool downloaded(const up::AppOffer &offer, const up::CancelCheck & /*cancelled*/) const override
    {
        return locked([&] { return cached.contains(offer.version); });
    }
    void download(const up::AppOffer &offer, const up::DownloadProgress &progress, const up::CancelCheck &cancelled) const override
    {
        locked([&] { calls.append("download " + QString::fromStdString(offer.version)); });
        progress(offer.size() / 4, offer.size());
        while (held) {
            QThread::msleep(5);
            if (cancelled()) {
                throw up::UpdateError(up::Code::Cancelled, "cancelled");
            }
        }
        locked([&] { needNetwork(); cached.insert(offer.version); });
    }
    up::AppRun startSetup(const QString &call) const
    {
        locked([&] { calls.append(call); });
        while (held) {
            QThread::msleep(5);
        }
        if (!setupFailure.empty()) {
            throw up::UpdateError(up::Code::Setup, setupFailure);
        }
        return run;
    }
    up::AppRun install(const up::AppOffer &offer) const override { return startSetup("install " + QString::fromStdString(offer.version)); }
    up::AppRun goBack() const override { return startSetup("back"); }
    std::optional<up::AptSource> aptSource() const override { return locked([&] { return apt; }); }
    void setAptSource(up::Channel channel, const up::CancelCheck & /*cancelled*/) const override
    {
        startSetup(QStringLiteral("source ") + up::channelName(channel));
        locked([&] { const_cast<StandIn *>(this)->apt->channel = channel; });
    }
    bool othersOpen() override { return others; }
    std::optional<up::AppUpdateResult> takeResult() override { return std::exchange(result, std::nullopt); }
};

struct Rig {
    QTemporaryDir dir;
    std::shared_ptr<StandIn> library = std::make_shared<StandIn>();
    std::unique_ptr<AppUpdater> updater;
    Rig() { library->offers[up::Channel::Main] = offerOf("0.3.3-main.9+g9999999"); }
    QString path() const { return dir.filePath("gui.ini"); }
    AppUpdater &open(const QString &version = kOwn)
    {
        updater.reset();
        updater = std::make_unique<AppUpdater>(path(), version, library);
        return *updater;
    }
    bool idle() const { return waitFor([&] { return updater->phase().isEmpty(); }); }
};

// The shell as main.cpp builds it, with the stand-in.
struct UpdateShell : Rig {
    LocalConnection connection;
    SafetyKeys keys;
    AppSettings settings{dir.filePath("app.ini")};
    QQmlApplicationEngine engine;
    QQuickWindow *window = nullptr;
    bool load()
    {
        initShellResources();
        connection.setSettingsPath(path());
        if (!updater) {
            open();
        }
        window = loadShell(engine, connection, keys, {{"appSettings", &settings}, {"appUpdater", updater.get()}});
        if (window) {
            window->resize(1920, 1400);
        }
        return window != nullptr;
    }
    QQuickItem *item(const char *name) const { return shownItem(window, name); }
    QString text(const char *name) const { return item(name) ? item(name)->property("text").toString() : QString(); }
    bool marked() const { return item("navSettings")->property("marked").toBool(); }
    bool click(const char *name) { return clickItem(window, name); }
    bool shot(const char *name) { return shotInBothThemes(engine, window, name); }
    // Confirms the open question, and holds the work it starts: the window can't be closed meanwhile.
    bool confirmAndHold()
    {
        library->held = true;
        return click("updateConfirm") && waitFor([&] { return item("appUpdateOverlay") != nullptr; }) && !window->close();
    }
};
} // namespace

class AppUpdateTests : public QObject {
    Q_OBJECT
private slots:
    // --- The settings file ------------------------------------------------------------

    void settingsAreCopiedForAnotherVersion()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("gui.ini");
        const auto read = [](const QString &file, const char *key) { return QSettings(file, QSettings::IniFormat).value(key); };
        prepareSettings(path, "1"); // a new file: nothing to copy
        QVERIFY(!QFile::exists(settingsCopyPath(path)));
        QCOMPARE(read(path, "file/format").toInt(), 1);
        {
            QSettings file(path, QSettings::IniFormat);
            file.setValue("appearance/theme", "light");
            file.beginWriteArray("recentAgents", 1);
            file.setArrayIndex(0);
            file.setValue("address", "pi:47620");
            file.setValue("token", "secret");
            file.endArray();
        }
        prepareSettings(path, "1");
        QVERIFY(!QFile::exists(settingsCopyPath(path))); // the same version
        prepareSettings(path, "2");
        const auto copy = settingsCopyPath(path);
        QCOMPARE(read(copy, "appearance/theme").toString(), QString("light"));
        QCOMPARE(read(copy, "recentAgents/1/address").toString(), QString("pi:47620"));
        QCOMPARE(read(copy, "file/version").toString(), QString("1"));
        QCOMPARE(read(path, "file/version").toString(), QString("2"));
        QCOMPARE(read(path, "recentAgents/1/token").toString(), QString("secret")); // in use, as before
        QFile raw(copy);
        QVERIFY(raw.open(QIODevice::ReadOnly));
        QVERIFY(!raw.readAll().contains("secret"));
    }
    void aNewerFormatFallsBackToTheCopy()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("gui.ini");
        const auto theme = [&] { return QSettings(path, QSettings::IniFormat).value("appearance/theme").toString(); };
        const auto format = [&] { return QSettings(path, QSettings::IniFormat).value("file/format").toInt(); };
        prepareSettings(path, "old");
        QSettings(path, QSettings::IniFormat).setValue("appearance/theme", "light");
        prepareSettings(path, "new", 2);
        QCOMPARE(format(), 2);
        QSettings(path, QSettings::IniFormat).setValue("appearance/theme", "something new");
        prepareSettings(path, "old");
        QCOMPARE(theme(), QString("light"));
        QCOMPARE(format(), 1);
        // Without a copy that it can read, it uses the file as it is.
        prepareSettings(path, "new", 2);
        QVERIFY(QFile::remove(settingsCopyPath(path)));
        prepareSettings(path, "old");
        QCOMPARE(theme(), QString("light"));
        QCOMPARE(format(), 2);
        QVERIFY(!QFile::exists(settingsCopyPath(path)));
    }
    void aReadOnlySettingsFileStillOpens()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("gui.ini");
        QVERIFY(writeFile(path, "[appearance]\ntheme=light\n"));
        QVERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::ReadUser));
        prepareSettings(path, "1");
        QCOMPARE(AppSettings(path).theme(), QString("light"));
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadUser | QFile::WriteUser);
    }

    // --- The updater ------------------------------------------------------------------

    void checksAtStartAndOnceADay()
    {
        Rig rig;
        auto &updater = rig.open();
        auto now = QDateTime::currentDateTime();
        updater.setNowForTest([&] { return now; });
        QVERIFY(updater.offer().isEmpty());
        updater.start();
        QVERIFY(rig.idle());
        QCOMPARE(rig.library->seen(), QStringList{"find main"}); // the channel of its own version
        QCOMPARE(updater.offer().value("version").toString(), QString("0.3.3-main.9+g9999999"));
        QVERIFY(updater.marked());
        QCOMPARE(updater.checkedAt(), now);
        now = now.addSecs(23 * 3600);
        updater.checkIfDue();
        QCOMPARE(rig.library->seen().size(), 1);
        now = now.addSecs(3600);
        updater.checkIfDue();
        QVERIFY(rig.idle());
        QCOMPARE(rig.library->seen().size(), 2);
        // A check that failed is made up for an hour later, and what was known stays.
        now = now.addDays(1);
        rig.library->fail("no network");
        updater.checkIfDue();
        QVERIFY(rig.idle());
        QCOMPARE(updater.error(), QString("The check failed: no network"));
        QVERIFY(updater.marked());
        updater.checkIfDue();
        QVERIFY(rig.idle());
        QCOMPARE(rig.library->seen().size(), 4);
        updater.setCheckDaily(false);
        now = now.addDays(2);
        updater.checkIfDue();
        QCOMPARE(rig.library->seen().size(), 4);
        rig.library->fail({});
        QVERIFY(!rig.open().checkDaily()); // remembered
    }
    void neverChecksByItself()
    {
        for (const QString version : {"0.3.2+gabcdef0", "0.3.3-main.5+g5555555.dirty", "0.3.2"}) {
            Rig rig;
            rig.library->here = version != "0.3.2"; // the release runs on Ubuntu here
            auto &updater = rig.open(version);
            QVERIFY(!updater.automatic());
            updater.start();
            QVERIFY(updater.phase().isEmpty());
            updater.checkNow();
            QVERIFY(rig.idle());
            QCOMPARE(rig.library->seen(), rig.library->here ? QStringList{"find main"} : QStringList{});
        }
    }
    void newsIsToldOnce()
    {
        Rig rig;
        rig.library->result = up::AppUpdateResult{"0.3.2", kOwn.toStdString(), true};
        rig.open().start();
        QVERIFY(rig.idle());
        QVERIFY(rig.updater->tell().value("text").toString().contains("changed from 0.3.2 to " + kOwn));
        QVERIFY(rig.updater->tell().value("text").toString().contains("0.3.3-main.9+g9999999 is available"));
        QVERIFY(!rig.updater->news());
        rig.updater->checkNow();
        QVERIFY(rig.idle());
        QVERIFY(!rig.updater->news());
        rig.library->result = up::AppUpdateResult{kOwn.toStdString(), "0.3.3-main.9+g9999999", false};
        rig.open().start();
        QVERIFY(rig.idle());
        QVERIFY(rig.updater->tell().value("text").toString().contains("0.3.3-main.9+g9999999 was not installed"));
        QVERIFY(!rig.updater->news()); // the same version again, at the next start
    }
    void declinedVersionsComeBackOnlyWhenAsked()
    {
        Rig rig;
        rig.library->own->left = "0.3.3-main.9+g9999999"; // the user went back from it
        rig.open().setAutoDownload(true);
        rig.updater->start();
        QVERIFY(rig.idle());
        QVERIFY(!rig.updater->marked());
        QVERIFY(!rig.updater->news());
        QVERIFY(rig.updater->offer().isEmpty());
        QCOMPARE(rig.updater->hidden(), QString("0.3.3-main.9+g9999999"));
        rig.updater->checkNow();
        QVERIFY(rig.idle());
        QVERIFY(!rig.updater->offer().isEmpty());
        QVERIFY(!rig.updater->marked());
        QCOMPARE(rig.library->seen(), (QStringList{"find main", "find main"})); // no download

        rig.library->own->left = "";
        rig.open().checkNow();
        QVERIFY(waitFor([&] { return rig.updater->offer().value("downloaded").toBool(); }));
        QVERIFY(rig.updater->marked());
        rig.updater->skip();
        QVERIFY(rig.updater->offer().isEmpty());
        QVERIFY(!rig.updater->marked());
        rig.open().start(); // remembered
        QVERIFY(rig.idle());
        QCOMPARE(rig.updater->hidden(), QString("0.3.3-main.9+g9999999"));
        rig.library->offers[up::Channel::Main] = offerOf("0.3.3-main.10+gaaaaaaa");
        rig.updater->setAutoDownload(false);
        rig.updater->checkNow();
        QVERIFY(rig.idle());
        QVERIFY(rig.updater->marked()); // the next one is offered again
    }
    void anotherChannelEndsWhatRuns()
    {
        Rig rig;
        rig.library->offers[up::Channel::Release] = offerOf("0.3.2", true);
        rig.open().checkNow();
        QVERIFY(rig.idle());
        rig.library->held = true;
        rig.updater->download();
        QVERIFY(waitFor([&] { return rig.updater->progress() > 0.2; }));
        QCOMPARE(rig.updater->phase(), QString("downloading"));
        rig.updater->setChannel("release");
        QVERIFY(rig.updater->offer().isEmpty());
        QVERIFY(rig.idle());
        QCOMPARE(rig.updater->offer().value("version").toString(), QString("0.3.2"));
        QVERIFY(rig.updater->offer().value("older").toBool());
        QVERIFY(!rig.updater->offer().value("downloaded").toBool());
        QVERIFY(!rig.updater->marked()); // an older one is no news
        rig.updater->setChannel("dev");
        QCOMPARE(rig.updater->channel(), QString("release"));
        QCOMPARE(rig.open().channel(), QString("release"));
        rig.library->held = false;
    }
    void downloadsAndInstalls()
    {
        Rig rig;
        auto &updater = rig.open();
        QSignalSpy quits(&updater, &AppUpdater::quitRequested);
        updater.install(false); // nothing is there yet
        updater.checkNow();
        QVERIFY(rig.idle());
        rig.library->fail("the line was cut");
        updater.download();
        QVERIFY(rig.idle());
        QCOMPARE(updater.error(), QString("The download failed: the line was cut"));
        rig.library->fail({});
        rig.library->held = true;
        updater.download();
        updater.cancel();
        QVERIFY(rig.idle());
        QVERIFY(updater.error().isEmpty());
        QVERIFY(!updater.offer().value("downloaded").toBool());
        rig.library->held = false;
        updater.download();
        QVERIFY(rig.idle());
        QVERIFY(updater.offer().value("downloaded").toBool());
        rig.library->setupFailure = "the administrator prompt was declined";
        updater.install(false);
        QCOMPARE(updater.phase(), QString("starting"));
        QVERIFY(rig.idle());
        QCOMPARE(updater.error(), QString("The installation failed: the administrator prompt was declined"));
        QCOMPARE(quits.count(), 0);
        rig.library->setupFailure.clear();
        updater.install(false);
        QVERIFY(waitFor([&] { return quits.count() == 1; }));
        QCOMPARE(updater.phase(), QString("starting")); // until the app has ended
        updater.checkNow();
        QCOMPARE(rig.library->seen().last(), QString("install 0.3.3-main.9+g9999999"));
    }
    void aBuildFolderInstallsNothing()
    {
        Rig rig;
        rig.library->own.reset();
        rig.open().setAutoDownload(true);
        rig.updater->start();
        QVERIFY(rig.idle());
        QVERIFY(!rig.updater->offer().isEmpty());
        rig.updater->install(false);
        rig.updater->install(true);
        QCOMPARE(rig.library->seen(), QStringList{"find main"});
    }
    void endsWithAJobRunning()
    {
        Rig rig;
        rig.open().checkNow();
        QVERIFY(rig.idle());
        rig.library->held = true;
        rig.updater->download();
        QElapsedTimer clock;
        clock.start();
        rig.updater.reset();
        QVERIFY(clock.elapsed() < 2000);
    }

    // --- The shell --------------------------------------------------------------------

    void theCardFollowsTheUpdate()
    {
        UpdateShell h;
        QVERIFY(h.load());
        QVERIFY(h.click("navSettings"));
        QVERIFY(waitFor([&] { return h.item("updateCard") != nullptr; }));
        QVERIFY(!h.item("updateOffer"));
        QCOMPARE(h.text("updateBack"), QString("Go back to 0.3.3-main.4+g4444444"));
        QVERIFY(h.shot("not-checked"));
        h.library->fail("the server can't be reached");
        QVERIFY(h.click("updateCheck"));
        QVERIFY(waitFor([&] { return h.text("updateError").contains("can't be reached"); }));
        QVERIFY(h.shot("failed"));
        h.library->fail({});
        QVERIFY(h.click("updateCheck"));
        QVERIFY(waitFor([&] { return h.item("updateDownload") != nullptr && h.updater->error().isEmpty(); }));
        QCOMPARE(h.text("updateOfferTitle"), QString("DriveLink 0.3.3-main.9+g9999999 is available"));
        QVERIFY(h.text("updateChanges").contains("<b>")); // plain text
        QVERIFY(h.marked());
        QVERIFY(h.shot("available"));
        h.library->held = true;
        QVERIFY(h.click("updateDownload"));
        QVERIFY(waitFor([&] { return h.text("updateProgress") == "Downloading: 25 %"; }));
        QVERIFY(h.shot("downloading"));
        h.library->held = false;
        QVERIFY(waitFor([&] { return h.item("updateInstall") != nullptr; }));
        QVERIFY(h.shot("downloaded"));
        QVERIFY(h.click("updateInstall"));
        QVERIFY(h.text("updateQuestionText").contains("installs 0.3.3-main.9+g9999999"));
        QVERIFY(h.shot("question"));
        QVERIFY(h.click("updateDecline"));
        QVERIFY(!h.item("updateQuestion"));

        // A check finds another version while the question is open: it isn't about that one.
        QVERIFY(h.click("updateInstall"));
        QVERIFY(h.item("updateQuestion"));
        h.library->locked([&] { h.library->offers[up::Channel::Main] = offerOf("0.3.3-main.10+gaaaaaaa"); });
        h.updater->checkNow();
        QVERIFY(waitFor([&] { return h.text("updateOfferTitle").contains("main.10+"); }) && h.idle());
        QVERIFY(!h.item("updateQuestion"));
        QVERIFY(!h.updater->installBlocked(false).isEmpty());
        QVERIFY(h.updater->installBlocked(true).isEmpty());
        h.library->locked([&] { h.library->offers[up::Channel::Main] = offerOf("0.3.3-main.9+g9999999"); });
        h.updater->checkNow();
        QVERIFY(waitFor([&] { return h.text("updateOfferTitle").contains("main.9+"); }) && h.idle());

        QVERIFY(h.click("updateBack"));
        QVERIFY(h.text("updateQuestionText").contains("goes back to 0.3.3-main.4+g4444444"));
        h.library->others = true;
        QVERIFY(h.click("updateConfirm"));
        QVERIFY(waitFor([&] { return h.text("shellToast").contains("Another DriveLink window"); }));
        QVERIFY(h.updater->phase().isEmpty());
        h.library->others = false;
        h.library->setupFailure = "the administrator prompt was declined";
        QVERIFY(h.click("updateBack"));
        QVERIFY(h.confirmAndHold()); // while Windows asks
        QVERIFY(h.shot("starting"));
        h.library->held = false;
        QVERIFY(waitFor([&] { return h.text("updateError").contains("declined"); }));
        QVERIFY(!h.item("appUpdateOverlay"));

        QVERIFY(h.click("updateSkip"));
        QVERIFY(!h.item("updateOffer"));
        QVERIFY(!h.marked());
        QVERIFY(h.updater->hidden() == "0.3.3-main.9+g9999999");
    }
    void onUbuntuItStartsItselfAgain()
    {
        UpdateShell h;
        h.library->apt = up::AptSource{};
        h.library->own = up::AppCopy{"/usr/bin", kOwn.toStdString(), "0.3.2", {}, true, {"drivelink", "drivelink-cli"}};
        h.library->cached.insert("0.3.3-main.9+g9999999");
        QVERIFY(h.load());
        QVERIFY(h.click("navSettings"));
        QVERIFY(waitFor([&] { return h.item("updateAptChannel") != nullptr; }));
        QCOMPARE(h.item("updateAptChannel")->property("value").toString(), QString("None"));
        QVERIFY(h.shot("ubuntu-not-checked"));

        QCOMPARE(h.text("updateSource"), QString("Use Main for apt"));
        h.library->setupFailure = "the password prompt was closed";
        QVERIFY(h.click("updateSource"));
        QVERIFY(waitFor([&] { return h.text("updateError").contains("prompt was closed"); }));
        QVERIFY(h.item("updateSource"));
        h.library->setupFailure.clear();
        h.library->held = true;
        QVERIFY(h.click("updateSource"));
        QVERIFY(h.window->property("passwordPrompt").toBool()); // blocks ARM, as the prompt covers DISARM
        h.library->held = false;
        QVERIFY(waitFor([&] { return h.item("updateAptChannel")->property("value").toString() == "Main"; }) && h.idle());
        QVERIFY(!h.item("updateSource")); // apt and this window agree
        QCOMPARE(h.library->seen().last(), QString("source main"));

        QVERIFY(h.click("updateBack"));
        QVERIFY(h.text("updateQuestionApt").contains("channel Release"));
        QVERIFY(h.text("updateQuestionApt").contains("It doesn't install "));
        QVERIFY(h.shot("ubuntu-back"));
        QVERIFY(h.click("updateDecline"));
        QVERIFY(h.click("updateCheck"));
        QVERIFY(waitFor([&] { return h.item("updateInstall") != nullptr; }));
        QVERIFY(h.click("updateInstall"));
        QVERIFY(h.text("updateQuestionApt").contains("channel Main"));
        QVERIFY(h.shot("ubuntu-question"));
        h.library->run = {true, true};
        QSignalSpy quits(h.updater.get(), &AppUpdater::quitRequested);
        QVERIFY(h.confirmAndHold()); // the packages are being replaced
        QVERIFY(h.shot("ubuntu-installing"));
        QVERIFY(h.updater->restartProgram().isEmpty());
        h.library->held = false;
        QVERIFY(waitFor([&] { return quits.count() == 1; }));
        QCOMPARE(h.updater->restartProgram(), QString("/usr/bin/drivelink-gui"));

        h.library->result = up::AppUpdateResult{"0.3.2", kOwn.toStdString(), true, true};
        h.open().start();
        QVERIFY(h.updater->tell().value("text").toString().contains("changed from 0.3.2"));
        QVERIFY(h.updater->tell().value("text").toString().contains("systemctl restart drivelink-agent"));
    }
    void aptsSourceInAnotherFile()
    {
        UpdateShell h;
        h.library->apt = up::AptSource{up::Channel::Release, "/etc/apt/sources.list.d/mine.list"};
        QVERIFY(h.load());
        QVERIFY(h.click("navSettings"));
        QVERIFY(waitFor([&] { return h.item("updateAptChannel") != nullptr; }));
        QVERIFY(!h.item("updateSource"));
        QCOMPARE(h.updater->aptInTheWay(), QString("/etc/apt/sources.list.d/mine.list"));
    }
    void theCardOfADevelopmentBuild()
    {
        UpdateShell h;
        h.library->own.reset();
        h.open("0.3.2+gabcdef0.dirty");
        QVERIFY(h.load());
        QVERIFY(h.click("navSettings"));
        QVERIFY(waitFor([&] { return h.item("updateNotInstallable") != nullptr; }));
        QVERIFY(!h.item("updateBack"));
        QVERIFY(!h.item("updateDaily")->isEnabled());
        QVERIFY(!h.item("updateAuto")->isEnabled());
        QVERIFY(h.click("updateCheck"));
        QVERIFY(waitFor([&] { return h.item("updateOffer") != nullptr; }));
        QVERIFY(!h.item("updateDownload"));
        QVERIFY(h.shot("development"));
    }
    void noCardWhereItCannotUpdate()
    {
        UpdateShell h;
        h.library->here = false;
        QVERIFY(h.load());
        QVERIFY(h.click("navSettings"));
        QVERIFY(waitFor([&] { return h.item("appearanceCard") != nullptr; }));
        QVERIFY(!h.item("updateCard"));
    }
    // Armed: no toast and no installation. Then the device is disconnected before the setup starts.
    void withADevice()
    {
        Fixture fixture;
        UpdateShell h;
        h.library->cached.insert("0.3.3-main.9+g9999999");
        QVERIFY(h.load());
        h.connection.connectTo(fixture.endpoint);
        QVERIFY(waitFor([&] { return h.connection.armEnabled(); }, 15000));
        h.connection.arm();
        QVERIFY(waitFor([&] { return h.connection.armState() == 1; }));
        h.updater->start();
        QVERIFY(h.idle());
        QTest::qWait(100);
        QVERIFY(h.updater->news());
        QVERIFY(!h.item("shellToast"));
        QVERIFY(h.marked());
        QVERIFY(h.click("navSettings"));
        QVERIFY(waitFor([&] { return h.item("updateInstall") != nullptr; }));
        QVERIFY(!h.item("updateInstall")->isEnabled());
        QVERIFY(!h.item("updateBack")->isEnabled());
        h.connection.disarm();
        QVERIFY(waitFor([&] { return h.text("shellToast").contains("is available"); }));

        // Armed again behind the question whether to disconnect.
        h.connection.rename("bench-a");
        QVERIFY(waitFor([&] { return h.connection.unsaved() && !h.connection.configBusy(); }));
        auto *dialog = h.window->findChild<QObject *>("disconnectDialog");
        QVERIFY(dialog);
        QVERIFY(h.click("updateInstall"));
        QVERIFY(h.click("updateConfirm"));
        QVERIFY(waitFor([&] { return dialog->property("visible").toBool(); }));
        QVERIFY(waitFor([&] { return h.connection.armEnabled(); }));
        h.connection.arm();
        QVERIFY(waitFor([&] { return h.connection.armState() == 1; }));
        QVERIFY(QMetaObject::invokeMethod(dialog, "accepted"));
        QTest::qWait(200);
        QVERIFY(h.connection.linked());
        QCOMPARE(h.connection.armState(), 1);
        QVERIFY(!h.library->seen().last().startsWith("install"));
        QVERIFY(QMetaObject::invokeMethod(dialog, "close"));
        h.connection.disarm();
        QVERIFY(waitFor([&] { return h.connection.armState() == 0 && !h.connection.controllingMotion(); }));
        h.connection.revert();
        QVERIFY(waitFor([&] { return !h.connection.unsaved() && !h.connection.configBusy(); }));

        QVERIFY(h.click("updateInstall"));
        h.library->setupFailure = "the setup did not start";
        QVERIFY(h.click("updateConfirm"));
        QVERIFY(waitFor([&] { return h.updater->error().contains("did not start"); }));
        QVERIFY(!h.connection.linked()); // and Settings still shows why
        QVERIFY(h.item("updateError"));
        QCOMPARE(h.library->seen().last(), QString("install 0.3.3-main.9+g9999999"));
    }
};

QTEST_MAIN(AppUpdateTests)
#include "test_app_update.moc"
