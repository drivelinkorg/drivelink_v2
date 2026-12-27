#include "aux_update_model.hpp"
#include "aux_status_model.hpp"
#include "device_models.hpp"
#include "ota_model.hpp"
#include <QCoreApplication>
#include <QStringList>
#include <QVariantList>
#include <algorithm>
#include <cmath>
#include <set>

namespace drivelink::gui {
namespace au=protocol::aux_update;
namespace defs=protocol::defs;
namespace {
using Phase=AuxUpdateJob::Phase;
using State=AuxUpdateState;
QString tr(const char *text) { return QCoreApplication::translate("AuxUpdate", text); }
// The dialog's rows, in the order an update goes through them.
int stepOf(State state) { return std::clamp(int(state)-int(State::Entering),0,int(State::Starting)-int(State::Entering)); }
QString digest(const AuxImage &image) { return shortDigest(image.sha256); }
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

void AuxUpdateJob::note(const AuxUpdateStatus &next) {
    status=next;
    if (au::isActive(next.state)) { reached=next.state; }
    erased=erased || reached>=State::Erasing;
}

QVariantMap auxUpdateView(const AuxUpdateJob &job) {
    const auto &s=job.status;
    const auto size=job.image?uint32_t(job.image->bytes.size()):0U;
    const auto version=job.image?QString::fromStdString(job.image->version):QString();
    const int current=job.phase==Phase::Done?stepOf(State::Starting)+1:stepOf(job.reached);
    QVariantList steps;
    auto add=[&](State state,const QString &label,const QString &detail) {
        const int row=stepOf(state);
        const char *mark=row<current?"pass":row>current?"pending":job.active()?"active":"fail";
        steps<<QVariantMap{{"label",label},{"state",QString::fromLatin1(mark)},{"detail",row<=current?detail:QString()}};
    };
    add(State::Entering,tr("Reach the bootloader"),{});
    add(State::Erasing,tr("Erase the old firmware"),s.erase_total?tr("%1 of %2 sectors").arg(s.erase_done).arg(s.erase_total):QString());
    add(State::Receiving,tr("Write %1").arg(version),current>stepOf(State::Receiving)?byteSize(size)
        :tr("%1 of %2").arg(byteSize(s.programmed),byteSize(size)));
    add(State::Verifying,tr("Verify SHA-256"),current>stepOf(State::Verifying) && job.image?tr("%1 matches").arg(digest(*job.image)):QString());
    add(State::Starting,tr("Start the new firmware"),job.phase==Phase::Done?tr("it answered"):QString());

    // What became of the aux, and what to do next.
    const QString after=job.interrupted?tr("Reconnect: the Aux page shows whether the update is unfinished.")
        :job.unconfirmed?tr("The device did not confirm that the update stopped. The Aux page shows whether it is unfinished.")
        :!job.erased?tr("This update erased nothing: the aux is as it was before.")
        // BOOT_APP is accepted by then: an abort only ends the wait for the new app.
        :job.reached==State::Starting && job.phase==Phase::Aborted?tr("The new firmware was already written, so it starts anyway. The link comes back once it answers.")
        :job.reached==State::Starting?tr("The new image is written, but it did not answer. Check that it suits this board, then try again.")
        :tr("Its old firmware is erased, so it waits in its bootloader and ARM stays blocked until an update completes. "
            "Try again with the same image to go on where this one stopped.");
    QString phase,title=tr("Update %1").arg(job.label),headline,note,tone=QStringLiteral("info"),progressLabel;
    double progress=-1;
    switch (job.phase) {
    case Phase::Running:
        phase=QString::fromLatin1(auxUpdateStateName(job.reached));
        progress=job.reached==State::Receiving?part(s.programmed,size):0;
        progressLabel=job.cancelRequested?tr("Aborting"):job.reached==State::Receiving?tr("Writing firmware"):
            tr("%1 is %2").arg(job.label,stateText(job.reached));
        note=job.reached==State::Starting?tr("ARM is refused until the update ends. The new firmware is written and starting.")
            :job.erased?tr("ARM is refused until the update ends. Abort leaves the aux waiting in its bootloader; the same image goes on from there.")
                       :tr("ARM is refused until the update ends. This update has erased nothing yet: Abort leaves the aux as it was.");
        break;
    case Phase::Done:
        phase=QStringLiteral("done");title=tr("%1 updated").arg(job.label);
        headline=tr("%1 runs %2").arg(job.label,version);
        tone=job.mismatch?QStringLiteral("pending"):QStringLiteral("ok");
        note=job.mismatch?tr("The main controller runs %1. ARM stays blocked until both versions match.").arg(job.mainVersion)
                         :tr("The link comes back by itself.");
        break;
    case Phase::Aborted:
        phase=QStringLiteral("aborted");title=tr("Update aborted");tone=QStringLiteral("pending");
        headline=job.unconfirmed?tr("%1 may still be updating").arg(job.label)
            :!job.erased?tr("%1 was not changed").arg(job.label)
            :job.reached==State::Starting?tr("%1 starts %2").arg(job.label,version)
            :tr("%1 has no firmware").arg(job.label);
        note=after;
        break;
    case Phase::Failed:
        phase=QStringLiteral("failed");title=tr("Update failed");tone=QStringLiteral("fault");
        headline=tr("Stopped at: %1").arg(steps.value(current).toMap().value("label").toString());
        note=job.message.isEmpty()?after:job.message+' '+after;
        break;
    }
    QString details;
    if (job.image) {
        details=tr("Aux %1 (%2:%3), image %4 (%5), version %6, %7, SHA-256 %8").arg(job.label).arg(job.node.type).arg(job.node.instance)
            .arg(job.fileName,byteSize(size),version,auxTargetText(job.image->target),QString::fromStdString(hex(job.image->sha256)));
        details+=tr("\nMain controller %1, stopped while %2, %3 of %4 bytes written, state %5, error %6 (detail %7)")
            .arg(job.mainVersion,stateText(job.reached)).arg(s.programmed).arg(size)
            .arg(QString::fromLatin1(auxUpdateStateName(s.state)),QString::fromLatin1(auxUpdateErrorName(s.error))).arg(s.error_detail);
        if (!job.message.isEmpty()) { details+=QStringLiteral("\n")+job.message; }
    }
    return {{"visible",true},{"phase",phase},{"stage",job.active()?stateText(job.reached):QString()},{"active",job.active()},{"title",title},{"headline",headline},{"tone",tone},
            {"fileName",job.fileName},{"size",byteSize(size)},
            {"versions",tr("image %1 · main controller %2").arg(version,job.mainVersion)},
            {"target",job.image?auxTargetText(job.image->target):QString()},{"sha",job.image?digest(*job.image):QString()},
            {"steps",steps},{"progress",progress},{"percent",progress<0?0:int(std::lround(progress*100))},{"progressLabel",progressLabel},
            {"note",note},{"details",details},{"canAbort",job.active() && !job.cancelRequested && job.reached!=State::Starting},{"canClose",!job.active()},
            {"canCopy",job.phase==Phase::Failed},{"canRetry",job.phase==Phase::Failed || job.phase==Phase::Aborted}};
}

QString auxTargetText(const au::Target &target) {
    QStringList parts;
    parts<<QString::fromUtf8(hwcaps::nameOf(static_cast<hwcaps::McuKind>(target.mcu_kind)));
    parts<<boardText(target.board_id);
    if (const auto link=au::imageLink(target.imageName())) {
        parts<<(link->i2c?tr("I2C %1 kHz").arg(link->clock_hz/1000):QStringLiteral("SPI"));
    }
    return parts.join(QStringLiteral(" · "));
}

QString auxFailureText(const Error &e,const AuxUpdateStatus &status) {
    if (status.state==State::Error) { return problemText(status); }
    if (e.kind==ErrorKind::Rejected) {
        return e.detail==uint8_t(defs::Detail::Unsupported)?tr("This instance has no aux controller to update.")
            :refusalText(e.result,e.detail)+'.';
    }
    // The library appends its cleanup in the CLI's words: the dialog has its own.
    const std::string what=e.what();
    return sentence(what.substr(0,what.find(';')));
}

bool auxIsRecovery(const AuxUpdateStatus &status) { return status.kind==defs::AuxUpdateKind::Recovery; }

QVariantMap auxImageView(const AuxImage &image,const QString &fileName,const QString &label,const DeviceInfo &main,
                         const std::optional<AuxUpdateStatus> &unfinished) {
    const auto version=QString::fromStdString(image.version),mainVersion=QString::fromStdString(main.firmware_version);
    QString problem,resume;
    if (!au::imageLink(image.target.imageName())) {
        const auto name=image.target.imageName();
        problem=tr("This is not an aux controller's image (it is \"%1\").").arg(QString::fromUtf8(name.data(),qsizetype(name.size())));
    } else if (unfinished) {
        if (auxIsRecovery(*unfinished)) {
            problem=tr("A recovery of an aux controller is unfinished. Abort it first.");
        } else if (unfinished->sha256!=image.sha256 || unfinished->size!=image.bytes.size()) {
            problem=tr("This is not the image of the unfinished update (SHA-256 %1). Choose that image, or abort the update first.")
                .arg(shortDigest(unfinished->sha256));
        } else {
            resume=tr("Goes on with the unfinished update at %1 of %2.").arg(byteSize(unfinished->next_offset),byteSize(unfinished->size));
        }
    }
    return {{"ok",problem.isEmpty()},{"problem",problem},{"label",label},{"fileName",fileName},{"size",byteSize(image.bytes.size())},
            {"version",version},{"versions",tr("image %1 · main controller %2").arg(version,mainVersion)},
            {"target",auxTargetText(image.target)},{"sha",digest(image)},
            {"mismatch",!auxVersionMatches(image,main)},{"resume",resume}};
}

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
        if (f.status && !f.own) {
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
    return {{"rows",rows},{"updateBlocked",f.updateBlocked},{"actionBlocked",f.actionBlocked},{"unfinished",unfinished},{"lastProblem",lastProblem}};
}
} // namespace drivelink::gui
