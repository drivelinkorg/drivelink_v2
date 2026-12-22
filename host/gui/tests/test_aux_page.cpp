// The Aux page: the pure status, board and channel views, the selected node
// on vdev's simulated auxes, and the page in the shell.
#include "aux_fixture.hpp"
#include "aux_status_model.hpp"
#include <drivelink/protocol/gen/type_link_aux.hpp>
#include <algorithm>
#include <map>

using namespace drivelink;
using namespace drivelink::gui;
using namespace drivelink::gui::test;
namespace aux=drivelink::protocol::defs::link_aux;

namespace {
constexpr uint8_t kAuxServo=0x26;
constexpr InstanceKey kNode{kLinkAux,0};

// A sample of the node's signals, as the live group delivers it.
struct Sample {
    LivePlan plan;LiveValues live;
    explicit Sample(const std::map<uint16_t,uint32_t> &values,InstanceKey node=kNode) {
        for(const auto &[id,value]:values) {plan.refs.push_back({node.first,node.second,id});live.values.push_back(value);}
        live.fresh=true;
    }
};
// A device that describes link.aux, the simulated bus and the aux servo.
DeviceSnapshot described() {
    DeviceSnapshot s;
    for(const uint8_t type:{kBusSim,kLinkAux,kAuxServo}) {s.types[type]=hardwareCatalogue()->types.at(type).config;}
    // The planning catalogue leaves out what a device sends for these.
    s.types[kLinkAux].items.at(aux::kTransport).enums={{1,"spi"},{2,"i2c"}};
    s.types[kLinkAux].items.at(aux::kEffectiveTimeoutMs).descriptor.unit="ms";
    return s;
}
ModelInstance instance(uint8_t type,uint8_t id,const char *label,std::map<uint16_t,uint32_t> params={},uint8_t state=0) {
    ModelInstance entry;entry.instance={type,id,0,state,label};
    for(const auto &[item,bits]:params) {
        entry.params[item]=decodeValue(hardwareCatalogue()->types.at(type).config.items.at(item).descriptor.value_type,bits);
    }
    return entry;
}
QString value(const QVariantMap &status,const char *key) {
    for(const auto &row:status["rows"].toList()) {if(row.toMap()["key"]==key) {return row.toMap()["value"].toString();}}
    return QStringLiteral("(no row)");
}
QVariantMap row(LocalConnection &c,const QString &key) {
    for(const auto &r:c.auxControllers()["rows"].toList()) {if(r.toMap()["key"]==key) {return r.toMap();}}
    return {};
}
// A param row of the page's table, by role name.
QVariant param(LocalConnection &c,const QString &key,int role) {
    auto *model=c.auxParams();
    for(int i=0;i<model->rowCount();++i) {if(model->index(i,0).data(ParamTable::Key)==key) {return model->index(i,0).data(role);}}
    return {};
}
// Two auxes on the bus with a servo on the first, at a rate a desktop can arm.
void twoAuxes(Client &c,AuxFixture &f) {
    const auto right=c.add(kLinkAux,"right_aux",0).instance;const auto servo=c.add(kAuxServo,"servo",0).instance;
    setParams(c,{{{kLinkAux,right,1},defs::wiringRef(kBusSim,f.bus)},{{kLinkAux,right,2},1}});
    setParams(c,{{{kAuxServo,servo,14},defs::wiringRef(kLinkAux,f.link)},{{kAuxServo,servo,1},5},{{kAuxServo,servo,15},0},{{kAuxServo,servo,16},0}});
    at100Hz(c);
}
bool running(LocalConnection &c) {return waitFor([&]{return c.auxStatus()["state"]=="Running";},15000);}
QString describe(LocalConnection &c) {const auto s=c.auxStatus();return s["state"].toString()+" / "+s["note"].toString();}
} // namespace

class AuxPageTests : public QObject {
    Q_OBJECT
private slots:
    void refusalTexts() {
        QVERIFY(auxRefusalText(0).isEmpty());
        QCOMPARE(auxRefusalText(0x0101),QString("A request was malformed"));
        QCOMPARE(auxRefusalText(0x0102),QString("A request came in the wrong state"));
        for(uint32_t reason=1;reason<=9;++reason) {
            const auto text=auxRefusalText(0x0200|reason);
            QVERIFY2(text.startsWith("A channel was refused: ") && text.size()>24,qPrintable(text));
        }
        QVERIFY(auxRefusalText(0x0301).contains("not configured"));QVERIFY(auxRefusalText(0x0302).contains("another configuration"));
        QVERIFY(auxRefusalText(0x0400).contains("support"));
        // Codes this GUI doesn't know stay readable.
        for(const uint32_t unknown:{0x0103u,0x020Au,0x0303u,0x0901u}) {
            QCOMPARE(auxRefusalText(unknown),QString("Refusal %1, reason %2").arg(unknown>>8).arg(unknown&0xFF));
        }
    }
    void statusStates_data() {
        QTest::addColumn<uint>("state");QTest::addColumn<uint>("program");QTest::addColumn<QString>("text");QTest::addColumn<QString>("tone");
        QTest::newRow("down")<<0u<<0u<<"No link"<<"fault";
        QTest::newRow("bootloader")<<0u<<1u<<"In its bootloader"<<"fault";
        QTest::newRow("hello")<<1u<<0u<<"Connecting"<<"pending";
        QTest::newRow("configuring")<<2u<<0u<<"Configuring"<<"pending";
        QTest::newRow("cyclic")<<3u<<0u<<"Running"<<"ok";
        QTest::newRow("reset")<<4u<<0u<<"Held in reset"<<"fault";
        QTest::newRow("updating")<<5u<<1u<<"Updating"<<"pending";
        QTest::newRow("unknown")<<9u<<0u<<"State 9"<<"fault";
    }
    void statusStates() {
        QFETCH(uint,state);QFETCH(uint,program);QFETCH(QString,text);QFETCH(QString,tone);
        const Sample sample({{aux::kState,state},{aux::kProgram,program},{aux::kLinkVersion,4}});
        const auto view=auxStatusView(described(),kNode,&sample.plan,&sample.live,{});
        QCOMPARE(view["state"].toString(),text);QCOMPARE(view["tone"].toString(),tone);
    }
    void statusRows() {
        const auto &board=hwcaps::kBoardWeactBlackpillF411AuxSpi;
        std::map<uint16_t,uint32_t> values{{aux::kState,3},{aux::kLinkVersion,4},{aux::kFwVersion,2u<<16|1u<<8|7u},{aux::kBuildId,0x3F2A},
            {aux::kMcu,uint32_t(hwcaps::McuKind::Stm32f411)},{aux::kTransport,1},{aux::kProgram,0},{aux::kLostCycles,12},{aux::kReplyAgeUs,900},
            {aux::kEffectiveTimeoutMs,50},{aux::kResetCount,2},{aux::kLastRefusal,0},{aux::kBoardId,uint32_t(board.id)},{aux::kHwcapsHash,board.hash}};
        const auto s=described();
        const Sample sample(values);auto view=auxStatusView(s,kNode,&sample.plan,&sample.live,{});
        QCOMPARE(value(view,"program"),QString("Firmware"));QCOMPARE(value(view,"version"),QString("2.1.7"));QCOMPARE(value(view,"build"),QString("00003f2a"));
        QCOMPARE(value(view,"mcu"),QString("stm32f411"));QCOMPARE(value(view,"board"),QString::fromUtf8(board.name));QCOMPARE(value(view,"transport"),QString("SPI"));
        QCOMPARE(value(view,"lost"),QString("12"));QCOMPARE(value(view,"age"),QString::fromUtf8("900 µs ago"));QCOMPARE(value(view,"timeout"),QString("50 ms"));
        QCOMPARE(value(view,"resets"),QString("2"));QCOMPARE(value(view,"refusal"),QString("None"));

        // Before a HELLO nothing it tells is shown, only what the main counts.
        values[aux::kLinkVersion]=0;values[aux::kState]=1;values[aux::kBoardId]=0;values[aux::kLastRefusal]=0x0203;
        const Sample before(values);view=auxStatusView(s,kNode,&before.plan,&before.live,{});
        for(const char *key:{"program","version","build","mcu","board","transport","age"}) {QVERIFY2(value(view,key).isEmpty(),key);}
        QCOMPARE(value(view,"lost"),QString("12"));QVERIFY(value(view,"refusal").contains("can't do this function"));

        // No sample, or an old one: no state and no value, never the last one.
        auto old=sample.live;old.fresh=false;
        for(const LiveValues *live:{static_cast<const LiveValues *>(nullptr),static_cast<const LiveValues *>(&old)}) {
            view=auxStatusView(s,kNode,&sample.plan,live,{});
            QVERIFY(view["state"].toString().isEmpty());QCOMPARE(view["tone"].toString(),QString("neutral"));
            for(const auto &r:view["rows"].toList()) {QVERIFY(r.toMap()["value"].toString().isEmpty());}
        }
        // Another node's sample is not this one's.
        QVERIFY(auxStatusView(s,{kLinkAux,1},&sample.plan,&sample.live,{})["state"].toString().isEmpty());
    }
    void reportedBoard() {
        const auto &spi=hwcaps::kBoardWeactBlackpillF411AuxSpi;const auto &i2c=hwcaps::kBoardWeactBlackpillF411AuxI2c;
        const QVariantList choices{QVariantMap{{"value",0}},QVariantMap{{"value",int(spi.id)}}};
        const auto board=[](uint32_t id,uint32_t hash) {
            const Sample s({{aux::kBoardId,id},{aux::kHwcapsHash,hash}});return auxReportedBoard(kNode,&s.plan,&s.live);
        };
        QCOMPARE(auxBoardChoice(board(uint32_t(spi.id),spi.hash),choices),int(spi.id));
        QCOMPARE(auxBoardChoice(board(uint32_t(spi.id),spi.hash+1),choices),0);  // another table
        QCOMPARE(auxBoardChoice(board(uint32_t(i2c.id),i2c.hash),choices),0);    // doesn't fit the bus
        QCOMPARE(auxBoardChoice(board(kSimSpiBoard,0xF0100001),choices),0);      // unknown here
        const auto &main=hwcaps::kBoardEsp32s3Devkit;
        QCOMPARE(auxBoardChoice(board(uint32_t(main.id),main.hash),choices),0);  // not an aux board
        QVERIFY(!board(0,0));QCOMPARE(auxBoardChoice(std::nullopt,choices),0);

        const Sample s({{aux::kBoardId,uint32_t(spi.id)},{aux::kHwcapsHash,spi.hash}});
        const auto view=auxStatusView(described(),kNode,&s.plan,&s.live,choices);
        QCOMPARE(view["reported"].toInt(),int(spi.id));QCOMPARE(view["reportedName"].toString(),QString::fromUtf8(spi.name));
    }
    // Running, staged, rewired and removed channels, and only this node's.
    void channels() {
        auto s=described();
        const auto to=[](uint8_t node) {return std::map<uint16_t,uint32_t>{{14,defs::wiringRef(kLinkAux,node)}};};
        s.configured={{{kLinkAux,0},instance(kLinkAux,0,"left_aux")},{{kLinkAux,1},instance(kLinkAux,1,"right_aux")},
            {{kAuxServo,0},instance(kAuxServo,0,"steer",to(0),1)},{{kAuxServo,1},instance(kAuxServo,1,"other",to(1))},
            {{kAuxServo,2},instance(kAuxServo,2,"moved",to(0))},{{kAuxServo,3},instance(kAuxServo,3,"gone",to(0))}};
        s.pending=s.configured;s.pending.erase({kAuxServo,3});
        s.pending[{kAuxServo,2}]=instance(kAuxServo,2,"moved",to(1));s.pending[{kAuxServo,4}]=instance(kAuxServo,4,"new",to(0));
        s.codes={{kAuxServo,4,2,1,2,"ConfigRejected"}};s.diagnostics={{kAuxServo,0,4,2,1}};
        const auto rows=auxChannels(s,kNode);
        QStringList labels;for(const auto &r:rows) {labels<<r.toMap()["label"].toString();}
        QCOMPARE(labels,QStringList({"steer","gone","new"}));
        QCOMPARE(rows[0].toMap()["conditions"].toString(),QString("ConfigRejected"));QCOMPARE(rows[0].toMap()["health"].toInt(),1);
        QCOMPARE(rows[1].toMap()["pending"].toString(),QString("remove"));
        QCOMPARE(rows[2].toMap()["pending"].toString(),QString("add"));QCOMPARE(rows[2].toMap()["health"].toInt(),0xFF);
        QCOMPARE(rows[0].toMap()["key"].toString(),QString("38:0"));
    }
    void stagedNodes() {
        auto s=std::make_shared<DeviceSnapshot>(described());
        s->configured={{{kLinkAux,0},instance(kLinkAux,0,"left_aux")}};s->pending=s->configured;
        s->pending[{kLinkAux,1}]=instance(kLinkAux,1,"right_aux");
        QCOMPARE(auxNodes(*hardwareCatalogue(),*s).size(),size_t(1));
        AuxCardFacts f;f.snapshot=s;f.nodes=auxNodes(*hardwareCatalogue(),*s,true);QCOMPARE(f.nodes.size(),size_t(2));
        const auto rows=auxCardView(f)["rows"].toList();
        QVERIFY(!rows[0].toMap()["staged"].toBool());QVERIFY(rows[1].toMap()["staged"].toBool());
        QCOMPARE(rows[1].toMap()["label"].toString(),QString("right_aux"));QCOMPARE(rows[1].toMap()["pending"].toString(),QString("add"));
    }
    // The live status of the selected aux, one slot, only while the page is shown.
    void liveStatus() {
        AuxFixture fixture(twoAuxes);AuxClient client;auto &[dir,c]=client;ConnectionFailureLog log(c);
        c.connectTo(fixture.endpoint);QVERIFY(settled(c));
        c.selectNode("38:0");QVERIFY(waitFor([&]{return c.live()["telemetry"].toBool();}));
        QCOMPARE(c.auxControllers()["rows"].toList().size(),2);QCOMPARE(c.auxNode()["key"].toString(),fixture.key);
        QVERIFY(c.auxStatus()["state"].toString().isEmpty()); // Layout holds the group
        c.setPage("auxControllers");QVERIFY2(running(c),qPrintable(describe(c)));
        const auto slot=c.liveSubscription();QVERIFY(slot);
        QCOMPARE(value(c.auxStatus(),"version"),QString::fromStdString(fixture.version));QCOMPARE(value(c.auxStatus(),"program"),QString("Firmware"));
        QVERIFY(value(c.auxStatus(),"board").contains("0xf010"));QCOMPARE(c.auxStatus()["reported"].toInt(),0);
        QCOMPARE(value(c.auxStatus(),"timeout"),QString("500 ms"));QCOMPARE(value(c.auxStatus(),"transport"),QString("SPI"));
        QVERIFY(!value(c.auxStatus(),"age").isEmpty());
        // Layout keeps its node, which has no live values now.
        QCOMPARE(c.selectedNode(),QString("38:0"));QVERIFY(!c.live()["telemetry"].toBool());

        c.selectAux("72:1");QCOMPARE(c.auxNode()["label"].toString(),QString("right_aux"));QVERIFY(c.auxStatus()["state"].toString().isEmpty());
        QVERIFY2(running(c),qPrintable(describe(c)));QCOMPARE(c.liveSubscription(),slot); // the same slot
        QVERIFY(value(c.auxStatus(),"timeout")!="500 ms");QCOMPARE(c.selectedNode(),QString("38:0"));
        c.selectAux("38:0");QCOMPARE(c.auxNode()["key"].toString(),QString("72:1")); // not an aux node

        c.setPage("device");QVERIFY(waitFor([&]{return !c.liveSubscription();}));
        bool freed=false;
        c.runOnDevice([&freed,slot](Client &device) {
            const auto list=device.groups();
            freed=std::ranges::any_of(list.groups,[&](const Group &g) {return g.kind==GroupKind::Subscription && g.id==*slot && !g.configured;});
        },[](const QString &) {});
        QVERIFY(waitFor([&]{return freed;}));
        c.setPage("layout");QVERIFY(waitFor([&]{return c.live()["telemetry"].toBool();}));
    }
    // Settings follow Layout's rules; the param filter of Layout doesn't apply.
    void settings() {
        AuxFixture fixture(twoAuxes);AuxClient client;auto &[dir,c]=client;ConnectionFailureLog log(c);
        c.connectTo(fixture.endpoint);QVERIFY(settled(c));c.setPage("auxControllers");
        c.setParamFilter(2,"nothing");
        const auto timeout=fixture.key+":4",node=fixture.key+":2";
        QCOMPARE(param(c,timeout,ParamTable::ValueText).toString(),QString("500"));QVERIFY(param(c,node,ParamTable::RebootRequired).toBool());
        QCOMPARE(c.auxNode()["wiring"].toList().size(),1);QCOMPARE(c.auxNode()["wiring"].toList()[0].toMap()["valueText"].toString(),QString("aux_bus"));
        QCOMPARE(c.auxNode()["channels"].toList().size(),1);QCOMPARE(c.auxNode()["channels"].toList()[0].toMap()["label"].toString(),QString("servo"));
        // A live one applies at once and is Unsaved; a reboot one is staged.
        c.setParamText(timeout,"600");QVERIFY(waitFor([&]{return param(c,timeout,ParamTable::ValueText)=="600" && param(c,timeout,ParamTable::Unsaved).toBool();}));
        c.setParamText(node,"5");QVERIFY(waitFor([&]{return param(c,node,ParamTable::IsPending).toBool() && c.pendingReboot();}));
        QCOMPARE(row(c,fixture.key)["pending"].toString(),QString("change"));
        c.discardPending();QVERIFY(waitFor([&]{return !param(c,node,ParamTable::IsPending).toBool() && !c.pendingReboot();}));
        // A refusal stays with its row until another aux is selected.
        c.setParamText(node,"300");QCOMPARE(param(c,node,ParamTable::EditState).toString(),QString("rejected"));
        c.selectAux("72:1");c.selectAux(fixture.key);QVERIFY(param(c,node,ParamTable::EditState).toString().isEmpty());

        QVERIFY(waitFor([&]{return c.armEnabled();},15000));c.arm();QVERIFY(waitFor([&]{return c.armState()==1;}));
        QVERIFY(!c.auxNode()["blocked"].toString().isEmpty());QVERIFY(param(c,timeout,ParamTable::Locked).toBool());
        c.setParamText(node,"5");QCOMPARE(param(c,node,ParamTable::EditState).toString(),QString("rejected"));QVERIFY(!c.pendingReboot());
        c.disarm();QVERIFY(waitFor([&]{return c.armState()==0;}));
    }
    // A staged aux is listed, takes its board before the reboot, and Layout's
    // channels plan with it.
    void stagedAux() {
        Fixture fixture;AuxClient client;auto &[dir,c]=client;ConnectionFailureLog log(c);
        c.connectTo(fixture.endpoint);QVERIFY(waitFor([&]{return c.ready() && c.snapshot()->status.has_value();}));
        QVERIFY(c.auxControllers()["rows"].toList().isEmpty());QVERIFY(c.auxNode().isEmpty());
        c.addInstance(kBusSim,"aux_bus",0);QVERIFY(waitFor([&]{return c.snapshot()->pending.contains({kBusSim,0});}));
        c.addInstance(kLinkAux,"new_aux",0);QVERIFY(waitFor([&]{return row(c,"72:0")["staged"].toBool();}));
        QCOMPARE(c.auxNode()["key"].toString(),QString("72:0"));QVERIFY(c.auxNode()["staged"].toBool());
        QVERIFY(c.auxNode()["hardware"].toMap()["boards"].toList().isEmpty()); // no bus yet
        c.setParamValue("72:0:1",defs::wiringRef(kBusSim,0));
        QVERIFY(waitFor([&]{return !c.auxNode()["hardware"].toMap()["boards"].toList().isEmpty();}));
        c.addInstance(kAuxServo,"servo",0);QVERIFY(waitFor([&]{return c.snapshot()->pending.contains({kAuxServo,0});}));
        c.setParamValue("38:0:14",defs::wiringRef(kLinkAux,0));QVERIFY(waitFor([&]{return c.auxNode()["channels"].toList().size()==1;}));
        const auto hardware=[&]{return c.layout()["hardware"].toMap();};
        QCOMPARE(c.selectedNode(),QString("38:0"));QCOMPARE(hardware()["auxKey"].toString(),QString("72:0"));QVERIFY(!hardware()["blocked"].toString().isEmpty());

        c.setPage("auxControllers");QVERIFY(c.auxStatus()["note"].toString().contains("Save and reboot"));QVERIFY(!c.liveSubscription());
        // No update state is asked for, and none blocks a reboot.
        QVERIFY(!c.auxUpdateStatus());QVERIFY(c.actionBlocked()["reboot"].toString().isEmpty());
        QVERIFY(!c.inspectAuxImage("72:0",write(dir,"new.bin",imageBytes(3000,"1.0.0")))["ok"].toBool());
        const auto board=int(hwcaps::BoardId::Esp32s3AuxDevkitSpi);
        c.declareAuxBoard("72:0",board);QCOMPARE(c.auxNode()["hardware"].toMap()["declared"].toInt(),board);
        QVERIFY2(hardware()["blocked"].toString().isEmpty(),qPrintable(hardware()["blocked"].toString()));
        QVERIFY(!hardware()["rows"].toMap()["38:0:1"].toMap()["choices"].toList().isEmpty());
        // It goes with the staged layout.
        c.discardPending();QVERIFY(waitFor([&]{return c.auxControllers()["rows"].toList().isEmpty() && c.auxNode().isEmpty();}));
    }
    // The page in the shell: live rows, an edit with Esc and DISARM, a channel
    // opened in Layout, and back from Layout's board button.
    void pageInShell() {
        initShellResources();
        AuxFixture fixture(twoAuxes);ShellWindow shell;auto &c=shell.connection;ConnectionFailureLog log(c);
        QVERIFY(shell.show(1920,1080));auto *window=shell.window;
        c.connectTo(fixture.endpoint);QVERIFY(settled(c));
        // Layout has rows of the same names: look inside the page.
        const auto on=[&](const char *page,const QString &name)->QQuickItem * {
            auto *root=shownItem(window,page);auto *item=root?visualChild(root,name):nullptr;return item && item->isVisible()?item:nullptr;
        };
        const auto aux=[&](const QString &name) {return on("auxControllersPage",name);};
        const auto click=[&](const std::function<QQuickItem *()> &item) {
            if(!waitFor([&]{return item() && item()->isEnabled();})) {return false;}
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,sceneCenter(item()));return true;
        };
        const auto text=[&](const QString &name,const char *inner=nullptr) {
            auto *item=aux(name);if(item && inner) {item=visualChild(item,inner);}
            return item?item->property("text").toString():QString();
        };
        QVERIFY(click([&]{return shownItem(window,"navAuxControllers");}));
        QVERIFY2(waitFor([&]{return text("auxState")=="Running";},15000),qPrintable(describe(c)));
        QCOMPARE(text("auxStatus_version","value"),QString::fromStdString(fixture.version));QCOMPARE(text("auxStatus_refusal","value"),QString("None"));
        QVERIFY(aux("auxUpdateButton") && !aux("auxUseReported"));
        QVERIFY(click([&]{return aux("auxItem1");}));QVERIFY(waitFor([&]{return text("auxLabel")=="right_aux" && text("auxState")=="Running";},15000));
        QVERIFY(!aux("auxChannel0"));
        QVERIFY(click([&]{return aux("auxItem0");}));QVERIFY(waitFor([&]{return text("auxLabel")=="left_aux";}));

        // Esc and DISARM cancel an open edit unsent; Enter sends it.
        const auto timeout=[&] {return param(c,fixture.key+":4",ParamTable::ValueText).toString();};
        const auto edit=[&](const char *value) {
            auto *row=aux("param_timeout_ms");auto *field=row?visualChild(row,"paramField"):nullptr;
            if(!field) {return false;}
            field->forceActiveFocus();if(!waitFor([&]{return field->hasActiveFocus();})) {return false;}
            field->setProperty("text",value);return true;
        };
        const auto shown=[&] {return visualChild(aux("param_timeout_ms"),"paramField")->property("text").toString();};
        auto before=fixture.disarms();
        QVERIFY(edit("700"));QTest::keyClick(window,Qt::Key_Escape);
        QVERIFY(waitFor([&]{return shown()=="500" && fixture.disarms()>before;}));
        before=fixture.disarms();QVERIFY(edit("700"));QVERIFY(click([&]{return shownItem(window,"disarmButton");}));
        QVERIFY(waitFor([&]{return shown()=="500" && fixture.disarms()>before;}));
        QTest::qWait(250);QCOMPARE(timeout(),QString("500"));
        QVERIFY(edit("700"));QTest::keyClick(window,Qt::Key_Return);QVERIFY(waitFor([&]{return timeout()=="700";}));

        // A channel opens in Layout; its board button leads back.
        QVERIFY(click([&]{return aux("auxChannel0");}));
        QVERIFY(waitFor([&]{return shownItem(window,"layoutPage") && c.selectedNode()=="38:0";}));
        c.selectAux("72:1");
        QVERIFY(click([&]{return on("layoutPage","layoutChooseBoard");}));
        QVERIFY(waitFor([&]{return aux("auxBoard") && text("auxLabel")=="left_aux";}));QVERIFY(!shownItem(window,"layoutPage"));
        c.declareAuxBoard(fixture.key,int(hwcaps::BoardId::Esp32s3AuxDevkitSpi));
        QVERIFY(waitFor([&]{return text("auxBoardNote").contains("Not checked");}));
        c.disconnectDevice();QVERIFY(waitFor([&]{return !c.closing();}));
    }
    // A staged aux: the page is there before the reboot, without an update.
    void stagedInShell() {
        initShellResources();
        Fixture fixture;ShellWindow shell;auto &c=shell.connection;
        QVERIFY(shell.show(1280,800));auto *window=shell.window;
        c.connectTo(fixture.endpoint);QVERIFY(waitFor([&]{return c.ready() && c.snapshot()->status.has_value();}));
        QVERIFY(!shownItem(window,"navAuxControllers"));
        c.addInstance(kLinkAux,"new_aux",0);
        QVERIFY(waitFor([&]{return shownItem(window,"navAuxControllers")!=nullptr;}));window->setProperty("page",4);
        QVERIFY(waitFor([&]{auto *note=shownItem(window,"auxStatusNote");return note && note->property("text").toString().contains("Save and reboot");}));
        QVERIFY(shownItem(window,"auxSettings") && !shownItem(window,"auxUpdateButton") && !shownItem(window,"auxBoard"));
        // Discarding it takes the page away.
        c.discardPending();QVERIFY(waitFor([&]{return !shownItem(window,"navAuxControllers") && window->property("page").toInt()==0;}));
        c.disconnectDevice();QVERIFY(waitFor([&]{return !c.closing();}));
    }
};
QTEST_MAIN(AuxPageTests)
#include "test_aux_page.moc"
