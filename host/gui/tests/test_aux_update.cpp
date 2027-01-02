// An aux controller's unfinished update in the GUI: the pure card view, the
// connection on vdev's simulated aux (bus.sim, link.aux), and the page in the
// shell. Installing is the Firmware page's (test_firmware_page.cpp).
#include "aux_fixture.hpp"
#include "aux_update_model.hpp"
#include <algorithm>
#include <iterator>
#include <memory>

using namespace drivelink;
using namespace drivelink::gui;
using namespace drivelink::gui::test;
using State=AuxUpdateState;

namespace {
QVariantMap unfinished(LocalConnection &c) {return c.auxControllers()["unfinished"].toMap();}
} // namespace

class AuxUpdateTests : public QObject {
    Q_OBJECT
private slots:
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
        // A recovery is named as one, and its failure in the library's words.
        f.aborting=false;u.kind=protocol::defs::AuxUpdateKind::Recovery;f.status=u;card=auxCardView(f);
        QVERIFY(card["unfinished"].toMap()["recovery"].toBool());QVERIFY(card["unfinished"].toMap()["text"].toString().startsWith("A recovery of left_aux"));
        f.aborting=true;QCOMPARE(auxCardView(f)["unfinished"].toMap()["text"].toString(),QString("Aborting the recovery of left_aux"));f.aborting=false;
        u.state=State::Error;u.error=protocol::defs::AuxUpdateError::Board;f.status=u;card=auxCardView(f);
        QVERIFY2(card["lastProblem"].toString().startsWith("The last recovery of left_aux failed. The bootloader is written"),qPrintable(card["lastProblem"].toString()));
        u.kind=protocol::defs::AuxUpdateKind::Update;
        f.aborting=false;u.state=State::Error;u.error=protocol::defs::AuxUpdateError::LinkLost;f.status=u;card=auxCardView(f);
        QVERIFY(card["unfinished"].toMap().isEmpty());QVERIFY(card["lastProblem"].toString().contains("left_aux failed. The aux stopped"));
    }
    void unfinishedUpdate() {
        AuxFixture fixture;const auto bytes=fixture.image(4000);fixture.leaveUnfinished(bytes);
        QTemporaryDir dir;LocalConnection c;c.setSettingsPath(dir.filePath("gui.ini"));ConnectionFailureLog log(c);
        c.connectTo(fixture.endpoint);QVERIFY(waitFor([&]{return c.ready() && !unfinished(c).isEmpty();},15000));
        QCOMPARE(unfinished(c)["key"].toString(),fixture.key);QVERIFY(unfinished(c)["progress"].toDouble()>0);
        QVERIFY(!c.armEnabled());QVERIFY(c.actionBlocked()["reboot"].toString().contains("Aux page"));
        QVERIFY(c.updateBlocked().contains("unfinished"));QVERIFY(c.layoutBlocked().contains("unfinished"));
        QVERIFY(waitFor([&]{return c.auxControllers()["actionBlocked"].toString().isEmpty();}));
        // A failed read changes nothing.
        fixture.command("drop-aux-update 1000");
        QVERIFY(waitFor([&]{return !c.auxControllers()["actionBlocked"].toString().isEmpty() || !c.lastError()["text"].toString().isEmpty();},20000));
        QVERIFY(!unfinished(c).isEmpty());fixture.command("drop-aux-update 0");
        QVERIFY(waitFor([&]{return c.auxControllers()["actionBlocked"].toString().isEmpty();},20000));
        c.discardAuxUpdate();QVERIFY(c.armBlockedReason().contains("aborted"));
        QVERIFY(waitFor([&]{return unfinished(c).isEmpty() && c.auxUpdateStatus() && c.auxUpdateStatus()->state==State::Idle;},15000));
    }
    // The state was never read: no reboot, as it could interrupt an update.
    void unreadStatusBlocksReboot() {
        AuxFixture fixture;AuxClient client;auto &[dir,c]=client;
        fixture.command("drop-aux-update 1000");c.connectTo(fixture.endpoint);
        QVERIFY(waitFor([&]{return c.ready() && c.actionBlocked()["reboot"].toString().contains("could not be read");},20000));
        fixture.command("drop-aux-update 0");
        QVERIFY(waitFor([&]{return c.actionBlocked()["reboot"].toString().isEmpty();},20000));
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
        QVERIFY(waitFor([&]{return enabled("auxDiscardButton");}));
        QCOMPARE(shownItem(window,"auxUnfinishedFirmware")==nullptr,recovery);
        QCOMPARE(shownItem(window,"auxUnfinishedNote")->property("text").toString().contains("aux-recover"),recovery);
        QTest::qWait(50);
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,sceneCenter(shownItem(window,"auxDiscardButton")));
        QVERIFY(waitFor([&]{return !shownItem(window,"auxUnfinished");}));
        // The page goes with the last aux.
        bool removed=false;
        c.runOnDevice([link=fixture.link](Client &client) {client.remove(kLinkAux,link);},[&](QString error) {
            removed=error.isEmpty();c.saveAndReboot();
        });
        QVERIFY(waitFor([&]{return removed && c.ready() && !shownItem(window,"navAuxControllers") && window->property("page").toInt()==0;},20000));
        c.disconnectDevice();QVERIFY(waitFor([&]{return !c.closing();}));
    }
};
QTEST_MAIN(AuxUpdateTests)
#include "test_aux_update.moc"
