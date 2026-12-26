// Aux controller updates in the GUI: the pure dialog and card views, the
// connection on vdev's simulated aux (bus.sim, link.aux), and the page and
// dialog in the shell.
#include "aux_fixture.hpp"
#include "aux_update_model.hpp"
#include <algorithm>
#include <iterator>
#include <memory>

using namespace drivelink;
using namespace drivelink::gui;
using namespace drivelink::gui::test;
using State=AuxUpdateState;
using Phase=AuxUpdateJob::Phase;

namespace {
constexpr int kUpdateMs=40000; // a hang guard: an update takes a few seconds
std::shared_ptr<const AuxImage> describe(const Bytes &bytes) {return std::make_shared<const AuxImage>(describeAuxImage(bytes));}
QString stepState(const QVariantMap &view,int i) {return view["steps"].toList().value(i).toMap()["state"].toString();}
QString describeJob(LocalConnection &c) {const auto v=c.auxUpdate();return v["phase"].toString()+": "+v["note"].toString()+" / "+c.lastError()["text"].toString();}
QVariantMap unfinished(LocalConnection &c) {return c.auxControllers()["unfinished"].toMap();}

// Connects and holds an update at 20 % of the image.
bool startAndHold(AuxFixture &fixture,AuxClient &client) {
    auto &[dir,c]=client;
    c.connectTo(fixture.endpoint);
    if(!settled(c) || !inspectedAux(c,fixture.key,write(dir,"new.bin",fixture.image(5000)))["ok"].toBool()) {return false;}
    c.setAuxUpdatePauseAt(20);c.startAuxUpdate(false);
    return waitFor([&]{return c.auxUpdate()["percent"].toInt()>=20;},kUpdateMs);
}
} // namespace

class AuxUpdateTests : public QObject {
    Q_OBJECT
private slots:
    void runningViews() {
        AuxUpdateJob job;job.image=describe(imageBytes(4096,"1.2.3"));job.fileName="aux.bin";job.label="left_aux";
        job.node={kLinkAux,1};job.mainVersion="1.2.3";
        auto view=auxUpdateView(job);
        QCOMPARE(view["phase"].toString(),QString("entering"));QCOMPARE(view["steps"].toList().size(),5);
        QCOMPARE(stepState(view,0),QString("active"));QVERIFY(view["note"].toString().contains("erased nothing yet"));
        QVERIFY(view["canAbort"].toBool() && view["active"].toBool() && !view["canClose"].toBool() && !view["canRetry"].toBool());

        AuxUpdateStatus s;s.size=4096;s.state=State::Erasing;s.erase_done=1;s.erase_total=2;job.note(s);view=auxUpdateView(job);
        QCOMPARE(stepState(view,1),QString("active"));QVERIFY(view["note"].toString().contains("waiting in its bootloader"));
        QCOMPARE(view["steps"].toList()[1].toMap()["detail"].toString(),QString("1 of 2 sectors"));
        s.state=State::Receiving;s.programmed=1024;job.note(s);view=auxUpdateView(job);
        QCOMPARE(view["phase"].toString(),QString("receiving"));QCOMPARE(view["stage"].toString(),QString("writing"));QCOMPARE(view["percent"].toInt(),25);QCOMPARE(stepState(view,2),QString("active"));
        s.state=State::Verifying;s.programmed=4096;job.note(s);QCOMPARE(stepState(auxUpdateView(job),3),QString("active"));
        s.state=State::Starting;job.note(s);QCOMPARE(stepState(auxUpdateView(job),4),QString("active"));
        QVERIFY(!auxUpdateView(job)["canAbort"].toBool());job.reached=State::Verifying;QVERIFY(auxUpdateView(job)["canAbort"].toBool());
        job.cancelRequested=true;view=auxUpdateView(job);
        QVERIFY(!view["canAbort"].toBool());QCOMPARE(view["progressLabel"].toString(),QString("Aborting"));
    }
    void endedViews() {
        AuxUpdateJob job;job.image=describe(imageBytes(4096,"1.2.3"));job.label="left_aux";job.mainVersion="1.2.3";
        auto ended=[&](Phase phase,State reached,const char *message="") {
            AuxUpdateJob j=job;AuxUpdateStatus s;s.size=4096;s.state=reached;j.note(s);j.phase=phase;j.message=message;return auxUpdateView(j);
        };
        auto view=ended(Phase::Done,State::Starting);
        QCOMPARE(view["tone"].toString(),QString("ok"));QCOMPARE(stepState(view,4),QString("pass"));
        QVERIFY(view["canClose"].toBool() && !view["canRetry"].toBool() && !view["canCopy"].toBool());
        job.mismatch=true;view=ended(Phase::Done,State::Starting);
        QCOMPARE(view["tone"].toString(),QString("pending"));QVERIFY(view["note"].toString().contains("ARM stays blocked"));job.mismatch=false;

        view=ended(Phase::Aborted,State::Entering);
        QVERIFY(view["note"].toString().contains("as it was before"));QVERIFY(view["headline"].toString().contains("not changed"));
        view=ended(Phase::Aborted,State::Receiving);
        QVERIFY(view["note"].toString().contains("go on where this one stopped"));QVERIFY(view["canRetry"].toBool());

        view=ended(Phase::Failed,State::Receiving,"The aux went away.");
        QCOMPARE(view["tone"].toString(),QString("fault"));QCOMPARE(stepState(view,2),QString("fail"));QCOMPARE(stepState(view,3),QString("pending"));
        QVERIFY(view["note"].toString().startsWith("The aux went away. Its old firmware is erased"));
        QVERIFY(view["canRetry"].toBool() && view["canCopy"].toBool() && view["details"].toString().contains("aux went away"));
        QVERIFY(ended(Phase::Failed,State::Starting)["note"].toString().contains("did not answer"));
        // The new app was told to start: the abort changes nothing on the aux.
        view=ended(Phase::Aborted,State::Starting);
        QVERIFY(view["headline"].toString().contains("starts 1.2.3"));QVERIFY(view["note"].toString().contains("starts anyway"));
        // An aux that a previous update erased has no old firmware to keep.
        job.erased=true;view=ended(Phase::Aborted,State::Entering);
        QVERIFY(view["headline"].toString().contains("has no firmware"));QVERIFY(view["note"].toString().contains("waits in its bootloader"));
        job.unconfirmed=true;view=ended(Phase::Aborted,State::Receiving);
        QVERIFY(view["headline"].toString().contains("may still be updating"));QVERIFY(view["note"].toString().contains("did not confirm"));
        job.interrupted=true;QVERIFY(ended(Phase::Failed,State::Receiving,"The link was lost.")["note"].toString().contains("Reconnect"));
    }
    // Every reason the device or the library gives is a sentence, without the CLI's advice.
    void failureTexts() {
        for(int e=1;e<=12;++e) {
            AuxUpdateStatus s;s.state=State::Error;s.error=protocol::defs::AuxUpdateError(e);
            const auto text=auxFailureText(Error(ErrorKind::Rejected,"x"),s);
            QVERIFY2(text.endsWith('.') && text[0].isUpper() && !text.contains("error "+QString::number(e)),qPrintable(text));
        }
        QCOMPARE(auxFailureText(Error(ErrorKind::Timeout,"the aux update made no progress; aborted: run the same update again to go on"),{}),
                 QString("The aux update made no progress."));
        const auto detail=[](defs::Detail d) {return auxFailureText(Error(ErrorKind::Rejected,"x",1,uint8_t(d)),{});};
        QVERIFY(detail(defs::Detail::AuxUpdateImage).contains("another bus"));
        AuxUpdateStatus board;board.state=State::Error;board.error=protocol::defs::AuxUpdateError::Board;board.error_detail=0xF010;
        QVERIFY(auxFailureText(Error(ErrorKind::Rejected,"x"),board).contains("the aux is board 0xf010"));
        QVERIFY(detail(defs::Detail::Unsupported).contains("no aux controller"));
        QVERIFY(detail(defs::Detail::AuxUpdateActive).contains("in progress"));
    }
    void imageViews() {
        DeviceInfo main;main.firmware_version="1.2.3-vdev";
        const auto image=describe(imageBytes(4096,"1.2.3","f411_i2c_100khz",uint8_t(hwcaps::McuKind::Stm32f411)));
        auto view=auxImageView(*image,"aux.bin","left_aux",main,{});
        QVERIFY(view["ok"].toBool() && !view["mismatch"].toBool() && view["resume"].toString().isEmpty());
        QVERIFY2(view["target"].toString().contains("I2C 100 kHz") && view["target"].toString().contains("f411"),qPrintable(view["target"].toString()));
        main.firmware_version="1.3.0";QVERIFY(auxImageView(*image,"aux.bin","left_aux",main,{})["mismatch"].toBool());

        AuxUpdateStatus left;left.state=State::Receiving;left.size=4096;left.sha256=image->sha256;left.next_offset=1024;
        view=auxImageView(*image,"aux.bin","left_aux",main,left);
        QVERIFY(view["ok"].toBool());QVERIFY(view["resume"].toString().contains("1.0 KB") || view["resume"].toString().contains("1 KB"));
        left.sha256[0]^=1;view=auxImageView(*image,"aux.bin","left_aux",main,left);
        QVERIFY(!view["ok"].toBool());QVERIFY(view["problem"].toString().contains("unfinished update"));
        // Not even its own image goes on with a recovery.
        left.sha256=image->sha256;left.kind=protocol::defs::AuxUpdateKind::Recovery;view=auxImageView(*image,"aux.bin","left_aux",main,left);
        QVERIFY(!view["ok"].toBool() && view["resume"].toString().isEmpty());QVERIFY(view["problem"].toString().contains("recovery"));
        // The main controller's own image is not an aux image.
        view=auxImageView(*describe(imageBytes(4096,"1.2.3","esp32s3")),"main.bin","left_aux",main,{});
        QVERIFY(!view["ok"].toBool());QVERIFY(view["problem"].toString().contains("esp32s3"));
    }
    void cardViews() {
        auto s=std::make_shared<DeviceSnapshot>();
        s->configured[{kLinkAux,1}].instance={kLinkAux,1,0,0,"left_aux"};
        s->codes={{kLinkAux,3,2,1,2,"AuxLinkDown"},{kLinkAux,4,2,1,2,"AuxVersion"}};
        s->diagnostics={{kLinkAux,1,3,2,1},{kLinkAux,1,4,1,1},{kLinkAux,2,3,2,1}};
        AuxCardFacts f;f.snapshot=s;f.nodes={{kLinkAux,1}};
        auto card=auxCardView(f);const auto row=card["rows"].toList().value(0).toMap();
        QCOMPARE(row["label"].toString(),QString("left_aux"));QCOMPARE(row["conditions"].toString(),QString("AuxLinkDown")); // active, this instance
        QVERIFY(card["unfinished"].toMap().isEmpty());
        AuxUpdateStatus u;u.node={kLinkAux,1};u.state=State::Receiving;u.size=4096;u.programmed=1024;f.status=u;card=auxCardView(f);
        QCOMPARE(card["unfinished"].toMap()["key"].toString(),QString("72:1"));QCOMPARE(card["unfinished"].toMap()["progress"].toDouble(),0.25);
        f.aborting=true;QVERIFY(auxCardView(f)["unfinished"].toMap()["text"].toString().startsWith("Aborting"));
        f.own=true;QVERIFY(auxCardView(f)["unfinished"].toMap().isEmpty());
        // A recovery is named as one, and its failure in the library's words.
        f.own=f.aborting=false;u.kind=protocol::defs::AuxUpdateKind::Recovery;f.status=u;card=auxCardView(f);
        QVERIFY(card["unfinished"].toMap()["recovery"].toBool());QVERIFY(card["unfinished"].toMap()["text"].toString().startsWith("A recovery of left_aux"));
        f.aborting=true;QCOMPARE(auxCardView(f)["unfinished"].toMap()["text"].toString(),QString("Aborting the recovery of left_aux"));f.aborting=false;
        u.state=State::Error;u.error=protocol::defs::AuxUpdateError::Board;f.status=u;card=auxCardView(f);
        QVERIFY2(card["lastProblem"].toString().startsWith("The last recovery of left_aux failed. The bootloader is written"),qPrintable(card["lastProblem"].toString()));
        u.kind=protocol::defs::AuxUpdateKind::Update;
        f.own=f.aborting=false;u.state=State::Error;u.error=protocol::defs::AuxUpdateError::LinkLost;f.status=u;card=auxCardView(f);
        QVERIFY(card["unfinished"].toMap().isEmpty());QVERIFY(card["lastProblem"].toString().contains("left_aux failed. The aux stopped"));
    }
    // A full update; what it refuses and blocks; an abort, then the same image again.
    void updateAndAbort() {
        AuxFixture fixture;AuxClient client;auto &[dir,c]=client;ConnectionFailureLog log(c);
        c.connectTo(fixture.endpoint);QVERIFY(settled(c));
        const auto card=c.auxControllers();QCOMPARE(card["rows"].toList().size(),1);
        QCOMPARE(card["rows"].toList()[0].toMap()["key"].toString(),fixture.key);
        QVERIFY(!inspectedAux(c,fixture.key,dir.filePath("missing.bin"))["ok"].toBool());
        QVERIFY(!inspectedAux(c,"1:1",write(dir,"x.bin",fixture.image(3000)))["ok"].toBool());
        c.startAuxUpdate(false);QVERIFY(c.auxUpdate().isEmpty()); // no image chosen

        // Another version needs the explicit choice.
        QVERIFY(inspectedAux(c,fixture.key,write(dir,"old.bin",imageBytes(3000,"9.8.7")))["mismatch"].toBool());
        c.startAuxUpdate(false);QVERIFY(c.auxUpdate().isEmpty());QVERIFY(c.lastError()["text"].toString().contains("version differs"));

        const auto image=write(dir,"new.bin",fixture.image(5000));
        const auto view=inspectedAux(c,fixture.key,QUrl::fromLocalFile(image).toString());
        QVERIFY2(view["ok"].toBool() && !view["mismatch"].toBool(),qPrintable(view["problem"].toString()));
        c.setAuxUpdatePauseAt(20);c.startAuxUpdate(false);
        QVERIFY(c.auxUpdate()["active"].toBool());QVERIFY(!c.armEnabled());QVERIFY(c.armBlockedReason().contains("aux controller update"));
        for(const char *action:{"save","reboot","saveAndReboot","factoryReset","update"}) {
            QVERIFY2(c.actionBlocked()[action].toString().contains("aux controller update"),action);
        }
        QVERIFY(!c.auxControllers()["updateBlocked"].toString().isEmpty());QVERIFY(unfinished(c).isEmpty());
        QVERIFY2(waitFor([&]{return c.auxUpdate()["percent"].toInt()>=20;},kUpdateMs),qPrintable(describeJob(c)));
        c.closeAuxUpdate();QVERIFY(c.auxUpdate()["active"].toBool()); // not while it runs
        c.abortAuxUpdate();
        QVERIFY2(waitFor([&]{return c.auxUpdate()["phase"]=="aborted";}),qPrintable(describeJob(c)));
        QVERIFY(c.auxUpdate()["note"].toString().contains("bootloader"));
        QVERIFY2(waitFor([&]{return c.auxUpdate()["retryBlocked"].toString().isEmpty();}),qPrintable(c.auxUpdate()["retryBlocked"].toString()));
        // The aux waits in its bootloader, which the card and ARM show.
        QVERIFY(waitFor([&]{return c.auxControllers()["rows"].toList()[0].toMap()["conditions"].toString().contains("Bootloader");},15000));
        QVERIFY(!c.armEnabled());

        // The same image goes on from where it stopped.
        std::vector<int> seen;const auto watch=connect(&c,&Connection::changed,this,[&] {
            if(c.auxUpdate()["phase"]=="receiving") {seen.push_back(c.auxUpdate()["percent"].toInt());}
        });
        c.setAuxUpdatePauseAt(-1);c.retryAuxUpdate();
        QVERIFY2(waitFor([&]{return c.auxUpdate()["phase"]=="done";},kUpdateMs),qPrintable(describeJob(c)));disconnect(watch);
        QVERIFY(!seen.empty());QVERIFY2(seen.front()>=20,qPrintable(QString::number(seen.front())));
        c.closeAuxUpdate();QVERIFY(c.auxUpdate().isEmpty());
        QVERIFY2(waitFor([&]{return c.armEnabled();},20000),qPrintable(c.armBlockedReason()));
        QVERIFY(waitFor([&]{return c.auxControllers()["rows"].toList()[0].toMap()["conditions"].toString().isEmpty();},15000));
        c.disconnectDevice();QVERIFY(waitFor([&]{return !c.closing();}));
    }
    // An image for another board: the device ends the update before it erases.
    void failedUpdate() {
        AuxFixture fixture;AuxClient client;auto &[dir,c]=client;
        c.connectTo(fixture.endpoint);QVERIFY(settled(c));
        const auto bytes=imageBytes(3000,fixture.version.c_str(),"sim_spi",kSimMcu,kSimSpiBoard+1);
        QVERIFY(inspectedAux(c,fixture.key,write(dir,"other.bin",bytes))["ok"].toBool());c.startAuxUpdate(false);
        QVERIFY2(waitFor([&]{return c.auxUpdate()["phase"]=="failed";},kUpdateMs),qPrintable(describeJob(c)));
        const auto note=c.auxUpdate()["note"].toString();
        QVERIFY2(note.contains("another MCU or board") && note.contains("as it was before"),qPrintable(note));
        c.closeAuxUpdate();
        QVERIFY(waitFor([&]{return c.auxControllers()["lastProblem"].toString().contains("another MCU or board");}));
        QVERIFY(waitFor([&]{return c.armEnabled();},20000));
    }
    // An update another host left: blocks, then goes on with its image only, or is aborted.
    void unfinishedUpdate_data() {
        QTest::addColumn<bool>("goOn");QTest::newRow("continue")<<true;QTest::newRow("abort")<<false;
    }
    void unfinishedUpdate() {
        QFETCH(bool,goOn);
        AuxFixture fixture;const auto bytes=fixture.image(4000);fixture.leaveUnfinished(bytes);
        QTemporaryDir dir;LocalConnection c;c.setSettingsPath(dir.filePath("gui.ini"));ConnectionFailureLog log(c);
        c.connectTo(fixture.endpoint);QVERIFY(waitFor([&]{return c.ready() && !unfinished(c).isEmpty();},15000));
        QCOMPARE(unfinished(c)["key"].toString(),fixture.key);QVERIFY(unfinished(c)["progress"].toDouble()>0);
        QVERIFY(!c.armEnabled());QVERIFY(c.actionBlocked()["reboot"].toString().contains("Aux page"));
        QVERIFY(c.updateBlocked().contains("unfinished"));QVERIFY(c.layoutBlocked().contains("unfinished"));
        QVERIFY(waitFor([&]{return c.auxControllers()["actionBlocked"].toString().isEmpty();}));
        QVERIFY(!c.auxControllers()["updateBlocked"].toString().isEmpty());
        QVERIFY(!inspectedAux(c,fixture.key,write(dir,"other.bin",fixture.image(4001)))["ok"].toBool());
        if(goOn) {
            const auto view=inspectedAux(c,fixture.key,write(dir,"same.bin",bytes));
            QVERIFY2(view["ok"].toBool() && !view["resume"].toString().isEmpty(),qPrintable(view["problem"].toString()));
            int first=-1;connect(&c,&Connection::changed,this,[&] {
                const auto job=c.auxUpdate();
                if(first<0 && job["phase"]=="receiving") {first=job["percent"].toInt();}
            });
            c.startAuxUpdate(false);
            QVERIFY2(waitFor([&]{return c.auxUpdate()["phase"]=="done";},kUpdateMs),qPrintable(describeJob(c)));
            QVERIFY2(first>0,qPrintable(QString::number(first))); // not from the start again
            QVERIFY2(waitFor([&]{return c.armEnabled();},20000),qPrintable(c.armBlockedReason()));
        } else {
            c.discardAuxUpdate();QVERIFY(c.armBlockedReason().contains("aborted"));
            QVERIFY(waitFor([&]{return unfinished(c).isEmpty() && c.auxControllers()["updateBlocked"].toString().isEmpty();}));
            QCOMPARE(c.auxUpdateStatus()->state,State::Idle);
        }
    }
    // The device answers no update request: the abort is not confirmed, and the
    // update keeps blocking until STATUS is read again.
    void unconfirmedAbort() {
        AuxFixture fixture;AuxClient client;auto &[dir,c]=client;
        QVERIFY2(startAndHold(fixture,client),qPrintable(describeJob(c)));
        fixture.command("drop-aux-update 1000");c.abortAuxUpdate();
        QVERIFY2(waitFor([&]{return !c.auxUpdate()["active"].toBool();},20000),qPrintable(describeJob(c)));
        QVERIFY2(c.auxUpdate()["note"].toString().contains("did not confirm"),qPrintable(describeJob(c)));
        QVERIFY(!c.armEnabled());
        // A failed read reports once and changes nothing.
        int failures=0;connect(&c,&Connection::notification,this,[&](const QString &,int) {++failures;});
        QVERIFY(waitFor([&]{return failures>0 || !c.lastError()["text"].toString().isEmpty();},20000));
        QVERIFY(c.actionBlocked()["reboot"].toString().contains("Aux page"));QVERIFY(!unfinished(c).isEmpty());
        fixture.command("drop-aux-update 0");
        QVERIFY(waitFor([&]{return c.auxControllers()["actionBlocked"].toString().isEmpty();},20000));
        c.discardAuxUpdate();
        QVERIFY(waitFor([&]{return c.auxUpdateStatus() && c.auxUpdateStatus()->state==State::Idle;},15000));
        QVERIFY(unfinished(c).isEmpty());
    }
    // The state was never read: no reboot, as it could interrupt an update.
    void unreadStatusBlocksReboot() {
        AuxFixture fixture;AuxClient client;auto &[dir,c]=client;
        fixture.command("drop-aux-update 1000");c.connectTo(fixture.endpoint);
        QVERIFY(waitFor([&]{return c.ready() && c.actionBlocked()["reboot"].toString().contains("could not be read");},20000));
        QVERIFY(!c.auxControllers()["updateBlocked"].toString().isEmpty());
        fixture.command("drop-aux-update 0");
        QVERIFY(waitFor([&]{return c.actionBlocked()["reboot"].toString().isEmpty();},20000));
    }
    void linkLostWhileWriting() {
        AuxFixture fixture;AuxClient client;auto &[dir,c]=client;
        QVERIFY2(startAndHold(fixture,client),qPrintable(describeJob(c)));
        fixture.process.kill();
        QVERIFY(waitFor([&]{return c.linkLost();},20000));
        QCOMPARE(c.auxUpdate()["phase"].toString(),QString("failed"));
        QVERIFY2(c.auxUpdate()["note"].toString().contains("Reconnect"),qPrintable(describeJob(c)));
        QVERIFY(!c.auxUpdate()["retryBlocked"].toString().isEmpty());
        c.retryAuxUpdate();QCOMPARE(c.auxUpdate()["phase"].toString(),QString("failed"));
        c.disconnectDevice();QVERIFY(waitFor([&]{return !c.closing();}));
    }
    // The main controller reboots under it: the update fails, and goes on after.
    void deviceRebootsWhileWriting() {
        AuxFixture fixture;AuxClient client;auto &[dir,c]=client;
        QVERIFY2(startAndHold(fixture,client),qPrintable(describeJob(c)));
        fixture.command("reboot");c.setAuxUpdatePauseAt(-1);
        QVERIFY(waitFor([&]{return c.linkLost();},20000)); // over TCP a reboot drops the link
        QCOMPARE(c.auxUpdate()["phase"].toString(),QString("failed"));c.retry();
        QVERIFY2(waitFor([&]{return c.auxUpdate()["retryBlocked"].toString().isEmpty();},20000),
            qPrintable(c.auxUpdate()["retryBlocked"].toString()));
        c.retryAuxUpdate();
        QVERIFY2(waitFor([&]{return c.auxUpdate()["phase"]=="done";},kUpdateMs),qPrintable(describeJob(c)));
    }
    // Disconnect aborts the running update before the link closes.
    void disconnectAborts() {
        AuxFixture fixture;AuxClient client;auto &[dir,c]=client;
        QVERIFY2(startAndHold(fixture,client),qPrintable(describeJob(c)));
        c.disconnectDevice();QVERIFY(waitFor([&]{return !c.closing();}));
        QVERIFY2(c.auxUpdate().isEmpty(),qPrintable(describeJob(c)));
        // vdev frees its one client slot a little later.
        AuxUpdateStatus status;status.state=State::Receiving;
        QVERIFY(waitFor([&] {
            try {Session s(fixture.endpoint.toStdString());Client client(s);client.info();status=client.auxUpdateStatus();}
            catch(const Error &) {return false;}
            return !au::isActive(status.state);
        }));
    }
    // The page and dialog in the shell: the nav item, the choice, Esc and
    // DISARM during an update, and the warning before a disconnect.
    void pageAndDialogInShell() {
        initShellResources();
        AuxFixture fixture;ShellWindow shell;auto &c=shell.connection;auto &dir=shell.dir;
        QVERIFY(shell.show(1920,1080));auto *window=shell.window;
        QVERIFY(!shownItem(window,"navAuxControllers"));
        c.connectTo(fixture.endpoint);QVERIFY(settled(c));
        const auto enabled=[&](const char *name) {auto *item=shownItem(window,name);return item && item->isEnabled();};
        const auto click=[&](const char *name) {return clickItem(window,name);};
        QVERIFY(click("navAuxControllers"));QVERIFY(waitFor([&]{return shownItem(window,"auxControllersPage")!=nullptr;}));
        QVERIFY(waitFor([&]{return enabled("auxUpdateButton");}));QVERIFY(!shownItem(window,"auxUnfinished"));
        auto *dialog=window->property("auxUpdateDialog").value<QQuickItem *>();QVERIFY(dialog && !dialog->isVisible());

        // Cancelling the picker disarms nothing; ARM is off just while it is open.
        auto &picker=*shellPicker(window);
        QVERIFY(opensPicker(window,"auxUpdateButton"));QVERIFY(pickerBlocksArm(window,c));
        auto before=fixture.disarms();QVERIFY(escapeCancelsPicker(window));
        QVERIFY(waitFor([&]{return c.armEnabled();}));QCOMPARE(fixture.disarms(),before);QVERIFY(!dialog->isVisible());

        // Another version installs only with the checkbox; Esc closes the choice.
        QVERIFY(opensPicker(window,"auxUpdateButton"));QVERIFY(pickFile(picker,write(dir,"old.bin",imageBytes(3000,"9.8.7"))));
        QVERIFY(waitFor([&]{return shownItem(window,"auxUpdateInstall")!=nullptr;}));QVERIFY(!enabled("auxUpdateInstall"));
        QVERIFY(window->property("modalOpen").toBool());
        QVERIFY(click("auxUpdateMismatch"));QVERIFY(waitFor([&]{return enabled("auxUpdateInstall");}));
        QTest::keyClick(window,Qt::Key_Escape);QVERIFY(waitFor([&]{return !dialog->isVisible();}));QVERIFY(c.auxUpdate().isEmpty());

        // Another image from the review: cancelled it stays, chosen it is replaced.
        const auto name=[&]{return dialog->property("choice").toMap()["fileName"].toString();};
        QVERIFY(opensPicker(window,"auxUpdateButton"));QVERIFY(pickFile(picker,dir.filePath("old.bin")));
        QVERIFY(waitFor([&]{return enabled("auxUpdateChooseAnother") && shownItem(window,"auxUpdateMismatch");}));
        QVERIFY(opensPicker(window,"auxUpdateChooseAnother"));QVERIFY(pickerBlocksArm(window,c));
        QVERIFY(dialog->isVisible() && !dialog->isEnabled());
        QVERIFY(escapeCancelsPicker(window));QVERIFY(dialog->isVisible());QCOMPARE(name(),QString("old.bin"));
        QVERIFY(opensPicker(window,"auxUpdateChooseAnother"));QVERIFY(pickFile(picker,write(dir,"new.bin",fixture.image(5000))));
        QVERIFY(waitFor([&]{return enabled("auxUpdateInstall");}));QCOMPARE(name(),QString("new.bin"));
        QVERIFY(!shownItem(window,"auxUpdateMismatch"));QVERIFY(c.auxUpdate().isEmpty());
        c.setAuxUpdatePauseAt(20);QVERIFY(click("auxUpdateInstall"));
        QVERIFY2(waitFor([&]{return c.auxUpdate()["percent"].toInt()>=20;},kUpdateMs),qPrintable(describeJob(c)));
        QVERIFY(shownItem(window,"auxUpdateProgress") && shownItem(window,"auxUpdateAbort") && !shownItem(window,"auxUpdateClose"));
        // Esc goes to the device and leaves the update running. The hold also
        // holds back its confirmation, so the button is pressed under the next one.
        before=fixture.disarms();QTest::keyClick(window,Qt::Key_Escape);
        QVERIFY(waitFor([&]{return fixture.disarms()>before;}));QVERIFY(c.auxUpdate()["active"].toBool() && dialog->isVisible());
        // Closing the window asks first.
        window->close();auto *ask=window->findChild<QObject *>("disconnectDialog");QVERIFY(ask);
        QVERIFY(waitFor([&]{return ask->property("visible").toBool();}));QVERIFY(ask->property("text").toString().contains("aborted first"));
        QMetaObject::invokeMethod(ask,"reject");QVERIFY(c.auxUpdate()["active"].toBool());

        QVERIFY(click("auxUpdateAbort"));QVERIFY(waitFor([&]{return enabled("auxUpdateRetry") && enabled("auxUpdateClose");}));
        QVERIFY(click("auxUpdateRetry"));
        QVERIFY2(waitFor([&]{return c.auxUpdate()["percent"].toInt()>=20;},kUpdateMs),qPrintable(describeJob(c)));
        before=fixture.disarms();QVERIFY(click("disarmButton"));QVERIFY(waitFor([&]{return fixture.disarms()>before;}));
        QVERIFY(c.auxUpdate()["active"].toBool());c.setAuxUpdatePauseAt(-1);
        QVERIFY2(waitFor([&]{return c.auxUpdate()["phase"]=="done";},kUpdateMs),qPrintable(describeJob(c)));
        QVERIFY(!shownItem(window,"auxUpdateRetry"));QVERIFY(click("auxUpdateClose"));QVERIFY(waitFor([&]{return !dialog->isVisible();}));
        // The page goes with the last aux.
        bool removed=false;
        c.runOnDevice([link=fixture.link](Client &client) {client.remove(kLinkAux,link);},[&](QString error) {
            removed=error.isEmpty();c.saveAndReboot();
        });
        QVERIFY(waitFor([&]{return removed && c.ready() && !shownItem(window,"navAuxControllers") && window->property("page").toInt()==0;},20000));
        c.disconnectDevice();QVERIFY(waitFor([&]{return !c.closing();}));
    }
    // The unfinished update on the page: its text and both choices, and the abort
    // from there. A ROM recovery that the CLI left blocks the same way, but
    // nothing continues it.
    void unfinishedInShell_data() {
        QTest::addColumn<bool>("recovery");QTest::newRow("update")<<false;QTest::newRow("recovery")<<true;
    }
    void unfinishedInShell() {
        QFETCH(bool,recovery);
        initShellResources();
        AuxFixture fixture([](Client &client,AuxFixture &f) {setParams(client,{{{kLinkAux,f.link,3},1}});});
        const auto bytes=recovery?imageBytes(2500,fixture.version.c_str(),"sim_boot_spi"):fixture.image(4000);
        fixture.leaveUnfinished(bytes,recovery?defs::AuxUpdateKind::Recovery:defs::AuxUpdateKind::Update);
        ShellWindow shell;auto &c=shell.connection;
        QVERIFY(shell.show(1920,1080));auto *window=shell.window;
        c.connectTo(fixture.endpoint);QVERIFY(waitFor([&]{return c.ready() && !unfinished(c).isEmpty();},15000));
        QCOMPARE(unfinished(c)["recovery"].toBool(),recovery);QVERIFY(!c.armEnabled());
        QCOMPARE(c.actionBlocked()["reboot"].toString().contains("recovery is unfinished: abort it"),recovery);
        window->setProperty("page",4);
        const auto enabled=[&](const char *name) {auto *item=shownItem(window,name);return item && item->isEnabled();};
        QVERIFY(waitFor([&]{return enabled("auxDiscardButton") && (recovery || enabled("auxContinueButton"));}));
        QCOMPARE(shownItem(window,"auxContinueButton")==nullptr,recovery);
        QCOMPARE(shownItem(window,"auxUnfinishedNote")->property("text").toString().contains("aux-recover"),recovery);
        QCOMPARE(inspectedAux(c,fixture.key,write(shell.dir,"same.bin",bytes))["ok"].toBool(),!recovery);
        if(!recovery) {
            // Continue takes only the image of this update, and begins nothing by itself.
            auto &picker=*shellPicker(window);auto *dialog=window->property("auxUpdateDialog").value<QQuickItem *>();
            QVERIFY(opensPicker(window,"auxContinueButton"));QVERIFY(window->property("imagePickerOpen").toBool());
            QVERIFY(pickFile(picker,write(shell.dir,"wrong.bin",fixture.image(4001))));
            QVERIFY(waitFor([&]{return shownItem(window,"auxUpdateProblem")!=nullptr;}));QVERIFY(!enabled("auxUpdateInstall"));
            const auto label=unfinished(c)["label"].toString();QVERIFY(!label.isEmpty());
            QCOMPARE(dialog->property("chooseTitle").toString(),"Continue the update of "+label); // also for a refused image
            QVERIFY(opensPicker(window,"auxUpdateChooseAnother"));QVERIFY(pickFile(picker,shell.dir.filePath("same.bin")));
            QVERIFY(waitFor([&]{return enabled("auxUpdateInstall");}));QVERIFY(dialog->property("resuming").toBool());
            QVERIFY(!unfinished(c).isEmpty() && c.auxUpdate().isEmpty());
            QVERIFY(clickItem(window,"auxUpdateCancel"));QVERIFY(waitFor([&]{return !dialog->isVisible();}));
        }
        if(recovery) {c.startAuxUpdate(false);QVERIFY(c.auxUpdate().isEmpty());}
        QVERIFY(!enabled("auxUpdateButton"));QTest::qWait(50);
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,sceneCenter(shownItem(window,"auxDiscardButton")));
        QVERIFY(waitFor([&]{return !shownItem(window,"auxUnfinished") && enabled("auxUpdateButton");}));
    }
};
QTEST_MAIN(AuxUpdateTests)
#include "test_aux_update.moc"
