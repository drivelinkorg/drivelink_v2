// Drive settings: what a pin's row says about its levels, the clock it follows,
// and the rating warning, on snapshots made by hand (vdev has no bus.spi); then
// the rows of a servo and of an aux on vdev.
#include "aux_fixture.hpp"
#include <drivelink/protocol/gen/diag_codes.hpp>
#include <drivelink/protocol/gen/type_actuator_aux_servo_pwm.hpp>
#include <drivelink/protocol/gen/type_actuator_servo_pwm.hpp>
#include <drivelink/protocol/gen/type_bus_spi.hpp>
#include <drivelink/protocol/gen/type_link_aux.hpp>

using namespace drivelink;
using namespace drivelink::gui;
using namespace drivelink::gui::test;
namespace spi=drivelink::protocol::defs::bus_spi;
namespace aux=drivelink::protocol::defs::link_aux;
namespace servo=drivelink::protocol::defs::actuator_servo_pwm;
namespace channel=drivelink::protocol::defs::actuator_aux_servo_pwm;

namespace {
constexpr InstanceKey kBus{spi::kTypeId,0},kOtherBus{spi::kTypeId,1},kNode{kLinkAux,0},kChannel{channel::kTypeId,0};
constexpr Ref kClock{spi::kTypeId,0,spi::kActualClockHz};
const uint8_t kPa5=hwcaps::stm32Pin('A',5);
enum : uint32_t {Auto,Low,Medium,High,VeryHigh};

// The registry hash a device with these types reports: a CRC-32 over their ids and hashes.
uint32_t registryHash(const PlanningCatalogue &catalogue,const DeviceSnapshot &s) {
    uint32_t crc=~catalogue.common_hash;
    for(const auto &[id,_]:s.types) {
        const uint64_t record=id|uint64_t(catalogue.types.at(id).hash)<<8; // and a zero byte
        for(int bit=0;bit<48;++bit) {crc=crc>>1^(((crc^uint32_t(record>>bit))&1)?0xEDB88320U:0U);}
    }
    return ~crc;
}

// An H723 with an SPI bus, one aux on it and a servo on that, and the view of one of them.
struct Bench {
    DeviceSnapshot s;
    AuxDeclarations boards;
    BusClocks clocks;
    const hwcaps::Board *main=&hwcaps::kBoardWeactMiniStm32h723;
    bool matched=true;
    Bench() {
        s.connected=s.ready=true;
        for(const uint8_t type:{defs::kSystemTypeId,defs::kLoopTypeId,spi::kTypeId,kBusSim,kLinkAux,channel::kTypeId}) {s.types[type]=hardwareCatalogue()->types.at(type).config;}
        s.info.loops={{0,"control",1000,1},{1,"slow",100,0}};
        s.configured={{kBus,instance(spi::kTypeId,0,"spi",{{spi::kSclk,kPa5},{spi::kSclkDrive,Auto},{spi::kBoot0,kPa5},{spi::kBoot0Drive,Auto}})},
            {kNode,instance(kLinkAux,0,"front",{{aux::kBus,defs::wiringRef(spi::kTypeId,0)},{aux::kNrst,255},{aux::kNrstDrive,Auto},
                {aux::kMisoDrive,Auto},{aux::kSdaDrive,Auto},{aux::kSclDrive,Auto}})},
            {kChannel,instance(channel::kTypeId,0,"steer",{{channel::kNode,defs::wiringRef(kLinkAux,0)},{channel::kPwmPin,hwcaps::stm32Pin('A',0)}})},
            {{defs::kLoopTypeId,0},instance(defs::kLoopTypeId,0,"control")},{{defs::kLoopTypeId,1},instance(defs::kLoopTypeId,1,"slow")}};
        for(auto &[key,entry]:s.configured) {defaults(key.first,entry.params);}
        defaults(defs::kSystemTypeId,s.system_params);s.pending_system_params=s.system_params;
        s.pending=s.configured;
    }
    void defaults(uint8_t type,std::map<uint16_t,Value> &params) const {
        for(const auto &[id,item]:s.types.at(type).items) {
            const auto &d=item.descriptor;
            if(d.kind==ItemKind::Param) {params.emplace(id,decodeValue(d.value_type,d.default_bits));}
        }
    }
    void mismatch() {
        constexpr auto code=defs::diag::codes::link_aux::kBoardMismatch;
        s.diagnostics={{uint8_t(code.source),kNode.second,code.code,3,1}}; // it happened, and is active
    }
    static void put(ModelInstance &entry,uint16_t id,uint32_t bits) {entry.params.at(id)=decodeValue(valueTypeOf(entry,id),bits);}
    static ValueType valueTypeOf(const ModelInstance &entry,uint16_t id) {
        return hardwareCatalogue()->types.at(entry.instance.type).config.items.at(id).descriptor.value_type;
    }
    void set(InstanceKey key,uint16_t id,uint32_t bits) {put(s.configured.at(key),id,bits);put(s.pending.at(key),id,bits);}
    DriveView view(InstanceKey key) const {
        auto device=s;const auto &catalogue=*hardwareCatalogue();
        device.info.platform.board_id=uint16_t(main->id);device.info.platform.hwcaps_hash=main->hash;
        device.info.descriptor_hash=registryHash(catalogue,s)+(matched?0:1);
        return driveView(catalogue,device,hardwareEditor(catalogue,device,key,boards),key,boards,clocks);
    }
    QVariantMap at(InstanceKey key,uint16_t id) const {return view(key).details[itemKey(key.first,key.second,id)].toMap();}
    QString note(InstanceKey key,uint16_t id) const {return at(key,id)["note"].toString();}
    QString warning(InstanceKey key,uint16_t id) const {return at(key,id)["warning"].toString();}
    QStringList choices(InstanceKey key,uint16_t id) const {
        QStringList names;for(const auto &c:at(key,id)["choices"].toList()) {names<<c.toMap()["name"].toString();}
        return names;
    }
};
} // namespace

class DriveTests : public QObject {
    Q_OBJECT
private slots:
    void spiPin() {
        Bench b;
        QCOMPARE(b.choices(kBus,spi::kSclkDrive),QStringList({"auto · medium","low · 12 MHz","medium · 60 MHz","high · 85 MHz","very_high · 100 MHz"}));
        // The host has no clock: none yet, or the driver reported 0.
        b.set(kBus,spi::kSclkDrive,Low);
        for(const bool reported:{false,true}) {
            if(reported) {b.clocks[kBus]=0;}
            QCOMPARE(b.note(kBus,spi::kSclkDrive),QString("low: 12 MHz · auto: medium (60 MHz) · bus clock not known yet"));
            QVERIFY(b.warning(kBus,spi::kSclkDrive).isEmpty());
        }
        b.clocks[kBus]=12'000'000;QVERIFY(b.warning(kBus,spi::kSclkDrive).isEmpty());
        b.clocks[kBus]=20'000'000;
        QCOMPARE(b.warning(kBus,spi::kSclkDrive),QString("low is rated 12 MHz, below the running 20 MHz clock"));
        // auto follows the clock, so it has no warning.
        b.set(kBus,spi::kSclkDrive,Auto);
        QCOMPARE(b.note(kBus,spi::kSclkDrive),QString("auto: medium (60 MHz) at the running 20 MHz clock"));
        b.clocks[kBus]=40'000'000;
        QCOMPARE(b.note(kBus,spi::kSclkDrive),QString("auto: high (85 MHz) at the running 40 MHz clock"));
        QCOMPARE(b.choices(kBus,spi::kSclkDrive).front(),QString("auto · high"));
        QVERIFY(b.warning(kBus,spi::kSclkDrive).isEmpty());
        QVERIFY(b.view(kBus).notice.isEmpty());
    }
    // BOOT0 is a pin of the same bus, but no clock runs on it.
    void otherPinOnABusWithAClock() {
        Bench b;b.clocks[kBus]=60'000'000;b.set(kBus,spi::kBoot0Drive,Low);
        QCOMPARE(b.note(kBus,spi::kBoot0Drive),QString("low: 12 MHz · auto: medium (60 MHz)"));
        QVERIFY(b.warning(kBus,spi::kBoot0Drive).isEmpty());
    }
    void chipWithoutRatings() {
        Bench b;b.main=&hwcaps::kBoardEsp32s3Devkit;b.clocks[kBus]=80'000'000;
        b.set(kBus,spi::kSclk,12);b.set(kBus,spi::kSclkDrive,Low);
        QCOMPARE(b.note(kBus,spi::kSclkDrive),QString("low: ~5 mA · auto: high (~20 mA)"));
        QVERIFY(b.warning(kBus,spi::kSclkDrive).isEmpty());
        QCOMPARE(b.choices(kBus,spi::kSclkDrive).back(),QString("very_high · ~40 mA"));
    }
    // The row describes the staged pin, and offers what both pins have (pin_drive/D-31).
    void stagedPin() {
        Bench b;const auto limited=hwcaps::stm32Pin('C',13); // low only
        Bench::put(b.s.pending.at(kBus),spi::kSclk,limited);b.set(kBus,spi::kSclkDrive,High);
        QCOMPARE(b.choices(kBus,spi::kSclkDrive),QStringList({"auto · low","low · 12 MHz"}));
        QCOMPARE(b.warning(kBus,spi::kSclkDrive),QString("The pin has no level high"));
        Bench::put(b.s.pending.at(kBus),spi::kSclk,kPa5);Bench::put(b.s.configured.at(kBus),spi::kSclk,limited);
        QCOMPARE(b.choices(kBus,spi::kSclkDrive),QStringList({"auto · medium","low · 12 MHz"}));
        QVERIFY(b.warning(kBus,spi::kSclkDrive).isEmpty());
        // Without a pin there is nothing to describe, and every level is accepted.
        b.set(kBus,spi::kSclk,255);
        QVERIFY(b.note(kBus,spi::kSclkDrive).isEmpty());QCOMPARE(b.choices(kBus,spi::kSclkDrive).size(),5);
    }
    void linkRoles() {
        Bench b;b.clocks[kBus]=10'000'000;b.set(kNode,aux::kMisoDrive,Low);
        auto view=b.view(kNode);
        QCOMPARE(view.rows.roles,std::set<uint16_t>{aux::kMisoDrive});
        QCOMPARE(view.rows.hidden,(std::set<uint16_t>{aux::kSdaDrive,aux::kSclDrive}));
        QCOMPARE(view.rows.beside,(std::map<uint16_t,uint16_t>{{aux::kNrst,aux::kNrstDrive}}));
        QVERIFY(view.notice.contains("hold_park"));QCOMPARE(view.clock,std::optional<Ref>(kClock));
        // The levels belong to the aux's chip, which only its board tells.
        QVERIFY(b.note(kNode,aux::kMisoDrive).contains("Choose the aux's board"));
        QVERIFY(b.choices(kNode,aux::kMisoDrive).isEmpty());QVERIFY(b.warning(kNode,aux::kMisoDrive).isEmpty());
        b.boards["front"]=hwcaps::BoardId::WeactBlackpillF411AuxSpi;
        QCOMPARE(b.warning(kNode,aux::kMisoDrive),QString("low is rated 4 MHz, below the running 10 MHz clock"));
        QCOMPARE(b.note(kNode,aux::kMisoDrive),QString("low: 4 MHz · auto: medium (25 MHz) at the running 10 MHz clock"));
        b.clocks[kBus]=0;QVERIFY(b.warning(kNode,aux::kMisoDrive).isEmpty());
        // A bus that takes either: the board decides, else all three (pin_drive/D-32).
        b.s.pending[{kBusSim,0}]=b.s.configured[{kBusSim,0}]=instance(kBusSim,0,"sim");
        b.set(kNode,aux::kBus,defs::wiringRef(kBusSim,0));
        QCOMPARE(b.view(kNode).rows.roles,std::set<uint16_t>{aux::kMisoDrive});QVERIFY(!b.view(kNode).clock);
        b.boards["front"]=hwcaps::BoardId::WeactBlackpillF411AuxI2c;
        QCOMPARE(b.view(kNode).rows.roles,(std::set<uint16_t>{aux::kSdaDrive,aux::kSclDrive}));
        QCOMPARE(b.note(kNode,aux::kSdaDrive),QString("auto: medium (25 MHz)"));
        b.boards.clear();QCOMPARE(b.view(kNode).rows.roles.size(),size_t(3));QVERIFY(b.view(kNode).rows.hidden.empty());
    }
    // A channel's pin is the aux's: its board, and its link's restart.
    void channelPin() {
        Bench b;b.set(kChannel,channel::kPwmPinDrive,Low);
        const auto view=b.view(kChannel);
        QCOMPARE(view.rows.beside,(std::map<uint16_t,uint16_t>{{channel::kPwmPin,channel::kPwmPinDrive}}));
        QVERIFY(view.notice.contains("restarts its link"));
        QVERIFY(b.note(kChannel,channel::kPwmPinDrive).contains("Choose the aux's board"));QVERIFY(b.choices(kChannel,channel::kPwmPinDrive).isEmpty());
        b.boards["front"]=hwcaps::BoardId::WeactBlackpillF411AuxSpi;
        QCOMPARE(b.note(kChannel,channel::kPwmPinDrive),QString("low: 4 MHz · auto: medium (25 MHz)"));
        QCOMPARE(b.choices(kChannel,channel::kPwmPinDrive).size(),5);
        b.set(kChannel,channel::kNode,0);
        QVERIFY(b.note(kChannel,channel::kPwmPinDrive).contains("Wiring"));
    }
    // An aux that reports another board says nothing about the main's pins.
    void boardMismatch() {
        Bench b;b.clocks[kBus]=20'000'000;b.boards["front"]=hwcaps::BoardId::WeactBlackpillF411AuxSpi;
        b.set(kBus,spi::kSclkDrive,Low);b.set(kNode,aux::kNrst,kPa5);b.set(kNode,aux::kMisoDrive,Low);
        const auto choices=b.choices(kBus,spi::kSclkDrive);const auto nrst=b.at(kNode,aux::kNrstDrive);
        QCOMPARE(nrst["note"].toString(),QString("auto: low (12 MHz)")); // open drain
        QVERIFY(!b.warning(kNode,aux::kMisoDrive).isEmpty());
        b.mismatch();
        QCOMPARE(b.choices(kBus,spi::kSclkDrive),choices);
        QCOMPARE(b.warning(kBus,spi::kSclkDrive),QString("low is rated 12 MHz, below the running 20 MHz clock"));
        QCOMPARE(b.at(kNode,aux::kNrstDrive),nrst);
        for(const auto &[key,id]:{std::pair{kNode,aux::kMisoDrive},std::pair{kChannel,channel::kPwmPinDrive}}) {
            QVERIFY(b.note(key,id).contains("reports another board"));
            QVERIFY(b.choices(key,id).isEmpty() && b.warning(key,id).isEmpty());
        }
        QCOMPARE(b.view(kNode).rows.roles,std::set<uint16_t>{aux::kMisoDrive});
    }
    // A clock holds until the bus leaves the layout, and only for its own bus (pin_drive/D-33).
    void clockBelongsToItsBus() {
        Bench b;const auto &catalogue=*hardwareCatalogue();
        const LivePlan plan{0,1,{{spi::kTypeId,0,spi::kSclk},kClock},0};
        LiveValues live{{99,10'000'000},true};
        QVERIFY(storeClocks(catalogue,b.s,plan,live,b.clocks));QCOMPARE(b.clocks,(BusClocks{{kBus,10'000'000}}));
        QVERIFY(!storeClocks(catalogue,b.s,plan,live,b.clocks));
        live={{99,20'000'000},false};QVERIFY(!storeClocks(catalogue,b.s,plan,live,b.clocks)); // not fresh
        QCOMPARE(b.clocks.at(kBus),10'000'000u);

        b.boards["front"]=hwcaps::BoardId::WeactBlackpillF411AuxSpi;
        QVERIFY(b.note(kNode,aux::kMisoDrive).contains("running 10 MHz"));
        // Rewired to another bus in the pending layout: that bus's clock, not known here.
        b.s.pending[kOtherBus]=instance(spi::kTypeId,1,"second");
        Bench::put(b.s.pending.at(kNode),aux::kBus,defs::wiringRef(spi::kTypeId,1));
        QVERIFY(b.note(kNode,aux::kMisoDrive).contains("not known yet"));QVERIFY(!b.view(kNode).clock); // it doesn't run
        pruneClocks(b.s,b.clocks);QCOMPARE(b.clocks.size(),size_t(1));
        b.s.pending.erase(kBus);pruneClocks(b.s,b.clocks);QVERIFY(b.clocks.empty());
        // It runs, and is sampled, until the reboot.
        live.fresh=true;QVERIFY(!storeClocks(catalogue,b.s,plan,live,b.clocks));QVERIFY(b.clocks.empty());
    }
    void clockSubscription() {
        Bench b;const auto own=livePlan(b.s,kNode,64);QVERIFY(own);
        const auto plan=livePlan(b.s,kNode,64,kClock);QVERIFY(plan);
        QCOMPARE(plan->refs.size(),own->refs.size()+1);QCOMPARE(plan->refs.back(),kClock);QCOMPARE(plan->hidden,0);
        // Its own signals first; one group samples one loop.
        QCOMPARE(livePlan(b.s,kNode,own->refs.size(),kClock)->refs,own->refs);
        b.s.configured.at(kBus).instance.loop=1;QCOMPARE(livePlan(b.s,kNode,64,kClock)->refs,own->refs);
        // The bus's own plan has the signal once.
        const auto bus=livePlan(b.s,kBus,64,kClock);QCOMPARE(std::ranges::count(bus->refs,kClock),1);
    }
    // The catalogue's ids can't be trusted then (pin_drive/D-34).
    void unknownDevice() {
        Bench b;b.matched=false;b.clocks[kBus]=20'000'000;
        for(const auto &key:{kBus,kNode}) {
            const auto view=b.view(key);
            QVERIFY(view.rows.beside.empty() && view.rows.roles.empty() && view.rows.hidden.empty());
            QVERIFY(view.details.isEmpty() && view.notice.isEmpty() && !view.clock);
        }
    }
    // A pin and its drive are one row, for the counts and the filters too.
    void tableRows() {
        Bench b;Bench::put(b.s.pending.at(kBus),spi::kBoot0,9);Bench::put(b.s.pending.at(kBus),spi::kMosiDrive,High);
        const auto s=std::make_shared<DeviceSnapshot>(b.s);const auto rows=b.view(kBus).rows;
        const QString sclk=itemKey(spi::kTypeId,0,spi::kSclk),drive=itemKey(spi::kTypeId,0,spi::kSclkDrive);
        ParamTable table;const auto show=[&](int filter,const QString &text={},bool armed=false) {
            table.reset(s,kBus,armed,{{drive,{"applied",{},{}}}},{drive},filter,text,rows);return table.rowCount();
        };
        const int all=show(0);QVERIFY(!paramRow(table,drive,ParamTable::Key).isValid());
        const auto beside=paramRow(table,sclk,ParamTable::Drive).toMap();
        QCOMPARE(beside["key"].toString(),drive);QCOMPARE(beside["valueText"].toString(),QString("auto"));
        QVERIFY(beside["unsaved"].toBool() && !paramRow(table,sclk,ParamTable::Unsaved).toBool());
        QCOMPARE(beside["editState"].toString(),QString("applied"));QVERIFY(!beside["locked"].toBool());
        QCOMPARE(table.total(),all);QCOMPARE(table.unsavedCount(),1);QCOMPARE(table.pendingCount(),2);QCOMPARE(table.changedCount(),3);
        QCOMPARE(show(1),3);QCOMPARE(show(2),2);QCOMPARE(show(0,"sclk.drive"),1);
        show(0,{},true);QVERIFY(paramRow(table,sclk,ParamTable::Drive).toMap()["locked"].toBool());
        // Without the view each setting is a row, as on a device nothing describes.
        table.reset(s,kBus,false,{},{},0,{});QVERIFY(table.rowCount()>all);QVERIFY(paramRow(table,drive,ParamTable::Key).isValid());
        // The aux's roles: only the bus's, and no group of their own.
        table.reset(s,kNode,false,{},{},0,{},b.view(kNode).rows);
        const auto miso=itemKey(kLinkAux,0,aux::kMisoDrive);
        QCOMPARE(paramRow(table,miso,ParamTable::Name).toString(),QString("miso.drive"));QVERIFY(paramRow(table,miso,ParamTable::Group).toString().isEmpty());
        QVERIFY(!paramRow(table,itemKey(kLinkAux,0,aux::kSdaDrive),ParamTable::Key).isValid());
        // Staged for removal, they keep the same rows until the reboot.
        auto removed=b;removed.s.pending.erase(kBus);removed.s.pending.erase(kNode);
        const auto gone=std::make_shared<DeviceSnapshot>(removed.s);
        for(const auto &key:{kBus,kNode}) {
            const auto view=removed.view(key);QVERIFY(view.details.isEmpty());
            table.reset(s,key,false,{},{},0,{},b.view(key).rows);const int before=table.total();
            table.reset(gone,key,false,{},{},0,{},view.rows);QCOMPARE(table.total(),before);
        }
        table.reset(gone,kBus,false,{},{},0,{},removed.view(kBus).rows);
        QVERIFY(paramRow(table,sclk,ParamTable::Drive).toMap()["readOnly"].toBool());
    }
    void notApplied() {
        Bench b;constexpr auto code=defs::diag::codes::link_aux::kDriveNotApplied;
        QVERIFY(auxDriveNote(b.s,kNode).isEmpty());
        b.s.diagnostics={{uint8_t(code.source),0,code.code,3,1}};QVERIFY(auxDriveNote(b.s,kNode).contains("default"));
        QVERIFY(auxDriveNote(b.s,{kLinkAux,1}).isEmpty());
        b.s.diagnostics.front().state=1;QVERIFY(auxDriveNote(b.s,kNode).isEmpty()); // it happened, and cleared
    }
    // A running servo on vdev: set, read back, at the pin, and refused while armed.
    void servoOnVdev() {
        Fixture fixture;uint8_t id=0;
        fixture.configure([&](Client &c) {
            id=c.add(servo::kTypeId,"steer",0).instance;
            setParams(c,{{{servo::kTypeId,id,servo::kPwmPin},8},{{servo::kTypeId,id,servo::kUnit},0},{{servo::kTypeId,id,servo::kLedcTimer},0}});
            at100Hz(c);
        });
        AuxClient client;auto &[dir,c]=client;ConnectionFailureLog log(c);
        c.connectTo(fixture.endpoint);QVERIFY(waitFor([&]{return c.armEnabled();},20000));
        const auto pin=itemKey(servo::kTypeId,id,servo::kPwmPin),drive=itemKey(servo::kTypeId,id,servo::kPwmPinDrive);
        c.selectNode(nodeKey(servo::kTypeId,id));
        const auto beside=[&]{return paramRow(*c.params(),pin,ParamTable::Drive).toMap();};
        const auto note=[&]{return c.layout()["hardware"].toMap()["rows"].toMap()[drive].toMap()["note"].toString();};
        QCOMPARE(beside()["key"].toString(),drive);QCOMPARE(note(),QString("auto: high (~20 mA)"));
        QVERIFY(c.layout()["hardware"].toMap()["driveNotice"].toString().isEmpty()); // the main's own pin
        c.setParamValue(drive,Low);
        QVERIFY(waitFor([&]{return beside()["valueText"]=="low" && beside()["editState"]=="applied";}));
        QCOMPARE(note(),QString("low: ~5 mA · auto: high (~20 mA)"));QCOMPARE(c.layout()["paramCounts"].toMap()["changed"].toInt(),1);
        QByteArray err;QVERIFY(waitFor([&]{fixture.process.waitForReadyRead(1);err+=fixture.process.readAllStandardError();return err.contains("pin 8 drive low");}));
        QVERIFY(armAndWait(c));
        QVERIFY(beside()["locked"].toBool());c.setParamValue(drive,High);QCOMPARE(beside()["editState"].toString(),QString("rejected"));
        c.disarm();QVERIFY(waitFor([&]{return c.armState()==0;}));QCOMPARE(beside()["valueText"].toString(),QString("low"));
        c.disconnectDevice();QVERIFY(waitFor([&]{return !c.closing();}));
    }
    // An aux's role on vdev: the rows follow the board, and the link comes back.
    void auxRoleOnVdev() {
        AuxFixture fixture([](Client &c,AuxFixture &) {at100Hz(c);});AuxClient client;auto &[dir,c]=client;ConnectionFailureLog log(c);
        c.connectTo(fixture.endpoint);QVERIFY(settled(c));c.setPage("auxControllers");
        const auto row=[&](uint16_t id,int role) {return paramRow(*c.auxParams(),itemKey(kLinkAux,fixture.link,id),role);};
        const auto hardware=[&]{return c.auxNode()["hardware"].toMap();};
        QVERIFY(hardware()["driveNotice"].toString().contains("restarts its link"));
        for(const auto id:{aux::kMisoDrive,aux::kSdaDrive,aux::kSclDrive}) {QVERIFY(row(id,ParamTable::Key).isValid());}
        c.declareAuxBoard(fixture.key,int(hwcaps::BoardId::Esp32s3AuxDevkitSpi));
        QVERIFY(row(aux::kMisoDrive,ParamTable::Key).isValid());QVERIFY(!row(aux::kSdaDrive,ParamTable::Key).isValid());
        const auto miso=itemKey(kLinkAux,fixture.link,aux::kMisoDrive);
        QCOMPARE(hardware()["rows"].toMap()[miso].toMap()["note"].toString(),QString("auto: high (~20 mA)"));
        QVERIFY(waitFor([&]{return c.auxStatus()["state"]=="Running";},15000));
        c.setParamValue(miso,Low);
        QVERIFY(waitFor([&]{return row(aux::kMisoDrive,ParamTable::ValueText)=="low" && row(aux::kMisoDrive,ParamTable::Unsaved).toBool();}));
        QVERIFY(waitFor([&]{return c.auxStatus()["state"]=="Running" && c.armEnabled();},15000));
        QVERIFY(c.auxNode()["driveNote"].toString().isEmpty());
        c.disconnectDevice();QVERIFY(waitFor([&]{return !c.closing();}));
    }
#ifdef DRIVELINK_GUI_BENCH_TESTS
    // Live P5 check: a real bus.spi on the H723 reports its actual clock to both
    // Layout (bus.spi rows) and the Aux page (miso.drive), and a level rated below it warns.
    void benchDrive() {
        const auto ep=qEnvironmentVariable("DRIVELINK_GUI_BENCH_ENDPOINT");
        if(ep.isEmpty()) QSKIP("DRIVELINK_GUI_BENCH_ENDPOINT not set");
        if(const auto busy=drivelink::gui::test::benchContention(); !busy.isEmpty()) QFAIL(qPrintable(busy));
        const auto expectMhz=qEnvironmentVariable("DRIVELINK_GUI_BENCH_SPI_MHZ");
        AuxClient client;auto &[dir,c]=client;ConnectionFailureLog log(c);
        c.connectTo(ep);
        QVERIFY2(waitFor([&]{return c.ready();},30000),qPrintable(c.lastError()["message"].toString()));
        const auto snap=c.snapshot();
        std::optional<InstanceKey> busKey,linkKey;
        for(const auto &[key,_]:snap->configured) {
            if(key.first==spi::kTypeId && !busKey) {busKey=key;}
            if(key.first==kLinkAux && !linkKey) {linkKey=key;}
        }
        QVERIFY2(busKey && linkKey,"benchDrive requires running bus.spi and link.aux instances");
        auto checkDrive=[&](const char *label,const QString &key,const std::function<QVariantMap()> &row,bool warn) {
            QVERIFY2(waitFor([&]{return row()["note"].toString().contains("at the running ");},15000),
                     qPrintable(row()["note"].toString()));
            if(!expectMhz.isEmpty()) {
                QVERIFY2(row()["note"].toString().contains(expectMhz+" MHz"),qPrintable(row()["note"].toString()));
            }
            qInfo("benchDrive %s: %s",label,qPrintable(row()["note"].toString()));
            if(!warn) return;
            c.setParamValue(key,Low);
            QVERIFY2(waitFor([&]{return row()["warning"].toString().contains("below the running");},10000),
                     qPrintable(row()["warning"].toString()));
            qInfo("benchDrive %s warning: %s",label,qPrintable(row()["warning"].toString()));
            c.setParamValue(key,Auto);
            QVERIFY(waitFor([&]{return row()["warning"].toString().isEmpty();},10000));
        };
        c.setPage("layout");c.selectNode(nodeKey(busKey->first,busKey->second));
        const auto sclkDrive=itemKey(busKey->first,busKey->second,spi::kSclkDrive);
        checkDrive("Layout sclk.drive",sclkDrive,[&]{return c.layout()["hardware"].toMap()["rows"].toMap()[sclkDrive].toMap();},
                   expectMhz.toDouble()>12.0);
        c.setPage("auxControllers");
        const auto auxKey=nodeKey(linkKey->first,linkKey->second);
        c.selectAux(auxKey);
        c.declareAuxBoard(auxKey,int(hwcaps::BoardId::WeactBlackpillF411AuxSpi));
        const auto misoDrive=itemKey(linkKey->first,linkKey->second,aux::kMisoDrive);
        checkDrive("Aux miso.drive",misoDrive,[&]{return c.auxNode()["hardware"].toMap()["rows"].toMap()[misoDrive].toMap();},true);
        c.disconnectDevice();QVERIFY(waitFor([&]{return !c.closing();},10000));
    }
#endif
};
QTEST_MAIN(DriveTests)
#include "test_drive.moc"
