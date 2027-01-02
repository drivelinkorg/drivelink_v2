#include "aux_update_model.hpp"
#include "aux_status_model.hpp"
#include "device_models.hpp"
#include "ota_model.hpp"
#include <QCoreApplication>
#include <QVariantList>
#include <algorithm>
#include <set>

namespace drivelink::gui {
namespace au=protocol::aux_update;
namespace defs=protocol::defs;
namespace {
using State=AuxUpdateState;
QString tr(const char *text) { return QCoreApplication::translate("AuxUpdate", text); }
// The library's sentences start in lower case, as the CLI prints them.
QString sentence(const std::string &text) {
    auto out=QString::fromStdString(text);
    if (!out.isEmpty()) { out[0]=out[0].toUpper(); }
    return out.endsWith('.') || out.isEmpty()?out:out+'.';
}
QString boardText(uint32_t id) {
    const auto *board=hwcaps::findBoard(static_cast<hwcaps::BoardId>(id));
    return board?QString::fromUtf8(board->name):tr("board 0x%1").arg(id,4,16,QLatin1Char('0'));
}
// Why an update that ended in Error did.
QString problemText(const AuxUpdateStatus &status) {
    if (status.error==defs::AuxUpdateError::Board && !auxIsRecovery(status)) {
        return tr("The image is for another MCU or board: the aux is %1.").arg(boardText(status.error_detail));
    }
    return sentence(auxUpdateProblem(status));
}
QString labelOf(const DeviceSnapshot &s, InstanceKey key) {
    const auto *entry=anyEntry(s,key);
    return entry?QString::fromStdString(entry->instance.label):tr("instance %1:%2").arg(key.first).arg(key.second);
}
QString keyText(InstanceKey key) { return QStringLiteral("%1:%2").arg(key.first).arg(key.second); }
double part(uint32_t done, uint32_t size) { return size?double(done)/size:0; }
QString stateText(State state,bool recovery=false) {
    switch (state) {
    case State::Entering: return recovery?tr("reaching the ROM bootloader"):tr("reaching the bootloader");
    case State::Erasing: return tr("erasing");
    case State::Receiving: return tr("writing");
    case State::Verifying: return tr("verifying");
    case State::Starting: return recovery?tr("starting the bootloader"):tr("starting the new firmware");
    default: return {};
    }
}
}

bool auxIsRecovery(const AuxUpdateStatus &status) { return status.kind==defs::AuxUpdateKind::Recovery; }

std::vector<InstanceKey> auxNodes(const PlanningCatalogue &catalogue,const DeviceSnapshot &snapshot,bool staged) {
    std::set<InstanceKey> nodes;
    const auto collect=[&](const auto &layout) {
        for (const auto &[key,entry]:layout) {
            const auto planned=catalogue.types.find(key.first);
            const auto described=snapshot.types.find(key.first);
            if (planned!=catalogue.types.end() && planned->second.spi_attachment && described!=snapshot.types.end() &&
                described->second.descriptor.name==planned->second.config.descriptor.name) {
                nodes.insert(key);
            }
        }
    };
    collect(snapshot.configured);
    if (staged) { collect(snapshot.pending); }
    return {nodes.begin(),nodes.end()};
}

QVariantMap auxCardView(const AuxCardFacts &f) {
    QVariantList rows;QVariantMap unfinished;QString lastProblem;
    if (f.snapshot) {
        const auto &s=*f.snapshot;
        for (const auto &node:f.nodes) {
            rows<<QVariantMap{{"key",keyText(node)},{"label",labelOf(s,node)},{"conditions",activeConditions(s,node)},
                {"staged",!configuredEntry(s,node)},{"pending",pendingState(s,node)}};
        }
        if (f.status) {
            const auto &u=*f.status;const InstanceKey node{u.node.type,u.node.instance};const auto label=labelOf(s,node);
            const bool recovery=auxIsRecovery(u);
            if (au::isActive(u.state)) {
                unfinished={{"key",keyText(node)},{"label",label},{"recovery",recovery},{"state",QString::fromLatin1(auxUpdateStateName(u.state))},
                    {"text",f.aborting?(recovery?tr("Aborting the recovery of %1"):tr("Aborting the update of %1")).arg(label)
                        :(recovery?tr("A recovery of %1 is unfinished: %2, %3 of %4 written"):tr("An update of %1 is unfinished: %2, %3 of %4 written"))
                            .arg(label,stateText(u.state,recovery),byteSize(u.programmed),byteSize(u.size))},
                    {"progress",part(u.programmed,u.size)}};
            } else if (u.state==State::Error) {
                lastProblem=(recovery?tr("The last recovery of %1 failed. %2"):tr("The last update of %1 failed. %2")).arg(label,problemText(u));
            }
        }
    }
    return {{"rows",rows},{"actionBlocked",f.actionBlocked},{"unfinished",unfinished},{"lastProblem",lastProblem}};
}
} // namespace drivelink::gui
