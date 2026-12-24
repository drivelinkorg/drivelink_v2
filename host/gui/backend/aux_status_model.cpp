#include "aux_status_model.hpp"
#include "device_models.hpp"
#include "layout_model.hpp"
#include "snapshot_util.hpp"
#include <drivelink/protocol/aux_link/session.hpp>
#include <drivelink/protocol/gen/diag_codes.hpp>
#include <drivelink/protocol/gen/type_link_aux.hpp>
#include <QCoreApplication>
#include <QStringList>
#include <algorithm>
#include <set>

namespace drivelink::gui {
namespace defs=protocol::defs;
namespace link=protocol::aux_link;
namespace aux=protocol::defs::link_aux;
namespace {
QString tr(const char *text) { return QCoreApplication::translate("AuxStatus", text); }
// Wire values of link.aux's `state` and `program` (protocol/defs/link.aux.yaml).
enum State : uint32_t { Down=0, Hello=1, Configuring=2, Cyclic=3, HeldInReset=4, Updating=5 };
enum Program : uint32_t { App=0, Bootloader=1 };

QString configureText(link::ConfigResult result) {
    using enum link::ConfigResult;
    switch (result) {
    case Ok: break;
    case UnknownClass: return tr("it doesn't serve this kind of channel");
    case NoSuchPin: return tr("its board has no such pin");
    case PinFunction: return tr("a pin can't do this function");
    case PinConflict: return tr("a pin is used twice, or by the link");
    case PeripheralBusy: return tr("no free peripheral unit");
    case FrequencyConflict: return tr("its timer runs at another frequency");
    case UnsafePin: return tr("an output on a pin that is unsafe at reset");
    case OutOfRange: return tr("a parameter is out of its range");
    case TooManyChannels: return tr("more channels than it serves");
    }
    return {};
}
QString stateText(uint32_t state, bool bootloader) {
    switch (state) {
    case Down: return bootloader?tr("In its bootloader"):tr("No link");
    case Hello: return tr("Connecting");
    case Configuring: return tr("Configuring");
    case Cyclic: return tr("Running");
    case HeldInReset: return tr("Held in reset");
    case Updating: return tr("Updating");
    default: return tr("State %1").arg(state);
    }
}
const char *stateTone(uint32_t state) {
    switch (state) {
    case Cyclic: return "ok";
    case Hello: case Configuring: case Updating: return "pending";
    default: return "fault";
    }
}
QString boardText(uint32_t id) {
    const auto *board=hwcaps::findBoard(static_cast<hwcaps::BoardId>(id));
    return board?QString::fromUtf8(board->name):tr("Unknown board 0x%1").arg(id,4,16,QLatin1Char('0'));
}
}

QString auxRefusalText(uint32_t refusal) {
    const uint32_t kind=refusal>>8U,reason=refusal&0xFFU;
    if (refusal==0) { return {}; }
    QString text;
    switch (kind) {
    case 1:
        text=reason==1?tr("A request was malformed"):reason==2?tr("A request came in the wrong state"):QString();
        break;
    case 2:
        if (link::isConfigResult(uint8_t(reason))) { text=configureText(link::ConfigResult(reason)); }
        if (!text.isEmpty()) { text=tr("A channel was refused: %1").arg(text); }
        break;
    case 3:
        text=reason==uint32_t(link::StartResult::NotConfigured)?tr("Start was refused: not configured")
            :reason==uint32_t(link::StartResult::EpochMismatch)?tr("Start was refused: another configuration"):QString();
        break;
    case 4: text=tr("It doesn't support a request"); break;
    default: break;
    }
    return text.isEmpty()?tr("Refusal %1, reason %2").arg(kind).arg(reason):text;
}

std::optional<PlanningBoardIdentity> auxReportedBoard(InstanceKey node, const LivePlan *plan, const LiveValues *live) {
    const auto id=sampledValue(plan,live,{node.first,node.second,aux::kBoardId});
    const auto hash=sampledValue(plan,live,{node.first,node.second,aux::kHwcapsHash});
    if (!id || !hash || *id==0) { return std::nullopt; }
    return PlanningBoardIdentity{static_cast<hwcaps::BoardId>(*id),*hash};
}
int auxBoardChoice(const std::optional<PlanningBoardIdentity> &reported, const QVariantList &choices) {
    if (!reported || !resolvePlanningAuxBoard({},reported,std::nullopt)) { return 0; }
    const int id=int(reported->id);
    return std::ranges::any_of(choices,[id](const QVariant &c) { return c.toMap()["value"].toInt()==id; })?id:0;
}

QVariantMap auxStatusView(const DeviceSnapshot &s, InstanceKey node, const LivePlan *plan, const LiveValues *live,
                          const QVariantList &boardChoices) {
    const auto at=[&](uint16_t id) { return sampledValue(plan,live,{node.first,node.second,id}); };
    // An item's value in the device's own words, with its unit.
    const auto text=[&](uint16_t id) {
        const auto bits=at(id);const auto *item=util::itemOf(s,node.first,id);
        if (!bits || !item) { return QString(); }
        const auto value=formatValue(*item,*bits);const auto unit=util::str(item->descriptor.unit);
        return unit.isEmpty()?value:value+' '+unit;
    };
    const auto version=at(aux::kFwVersion),build=at(aux::kBuildId),program=at(aux::kProgram),mcu=at(aux::kMcu);
    const bool hello=at(aux::kLinkVersion).value_or(0)!=0;
    const auto known=[&](const QString &value) { return hello?value:QString(); };
    const auto age=at(aux::kReplyAgeUs),refusal=at(aux::kLastRefusal);
    const auto reported=auxReportedBoard(node,plan,live);
    QVariantList rows;
    const auto add=[&](const char *key,const QString &label,const QString &value) {
        rows<<QVariantMap{{"key",key},{"label",label},{"value",value}};
    };
    add("program",tr("Runs"),known(program==App?tr("Firmware"):program==Bootloader?tr("Bootloader"):text(aux::kProgram)));
    add("version",tr("Version"),known(version?QStringLiteral("%1.%2.%3").arg(*version>>16U).arg((*version>>8U)&0xFFU).arg(*version&0xFFU):QString()));
    add("build",tr("Build"),known(build?QStringLiteral("%1").arg(*build,8,16,QLatin1Char('0')):QString()));
    add("mcu",tr("MCU"),known(mcu?QString::fromUtf8(hwcaps::nameOf(static_cast<hwcaps::McuKind>(*mcu))):QString()));
    add("board",tr("Board"),reported?boardText(uint32_t(reported->id)):QString());
    add("transport",tr("Transport"),known(text(aux::kTransport).toUpper()));
    add("lost",tr("Lost cycles"),text(aux::kLostCycles));
    add("age",tr("Last reply"),hello && age?tr("%1 ago").arg(ageText(*age)):QString());
    add("timeout",tr("Watchdog timeout"),text(aux::kEffectiveTimeoutMs));
    add("resets",tr("Resets"),text(aux::kResetCount));
    add("refusal",tr("Last refusal"),refusal?(*refusal?auxRefusalText(*refusal):tr("None")):QString());
    const auto state=at(aux::kState);const auto choice=auxBoardChoice(reported,boardChoices);
    return {{"state",state?stateText(*state,hello && program==Bootloader):QString()},{"tone",state?stateTone(*state):"neutral"},
            {"rows",rows},{"reported",choice},{"reportedName",choice?boardText(uint32_t(choice)):QString()}};
}

QString activeConditions(const DeviceSnapshot &s, InstanceKey key) {
    QStringList names;
    for (const auto &d:s.diagnostics) {
        if (d.source!=key.first || d.instance!=key.second || !(d.state&2)) { continue; }
        const auto code=std::ranges::find_if(s.codes,[&](const auto &c) { return c.source==d.source && c.code==d.code; });
        if (code!=s.codes.end()) { names<<util::str(code->name); }
    }
    return names.join(QStringLiteral(", "));
}

QString auxDriveNote(const DeviceSnapshot &s, InstanceKey key) {
    constexpr auto code=protocol::defs::diag::codes::link_aux::kDriveNotApplied;
    const bool active=std::ranges::any_of(s.diagnostics,[&](const auto &d) {
        return d.source==uint8_t(code.source) && d.instance==key.second && d.code==code.code && (d.state&2);
    });
    return active?tr("The aux didn't take every level set here, and runs those pins at their default. Its firmware is older or refused the levels, or its chip or pin lacks one."):QString();
}

QVariantList auxChannels(const DeviceSnapshot &s, InstanceKey node) {
    const auto wired=[&](const ModelInstance &entry, uint8_t type) {
        return std::ranges::any_of(util::itemsOf(s,type),[&](const auto &item) {
            return isWiring(item.second.descriptor) &&
                util::paramBits(&entry,item.first)==defs::wiringRef(node.first,node.second);
        });
    };
    std::set<InstanceKey> keys;
    for (const auto *layout:{&s.configured,&s.pending}) {
        for (const auto &[key,entry]:*layout) { keys.insert(key); }
    }
    QVariantList rows;
    for (const auto &key:keys) {
        const auto *entry=anyEntry(s,key);const auto *running=configuredEntry(s,key);
        if (!entry || !wired(*entry,key.first)) { continue; }
        const int health=running?running->instance.state:0xFF;
        rows<<QVariantMap{{"key",nodeKey(key.first,key.second)},{"label",util::str(entry->instance.label)},
            {"typeName",typeName(s,key.first)},{"health",health},{"healthText",healthText(uint8_t(health))},
            {"pending",pendingState(s,key)},{"conditions",activeConditions(s,key)}};
    }
    return rows;
}
} // namespace drivelink::gui
