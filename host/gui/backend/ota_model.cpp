#include "ota_model.hpp"
#include <drivelink/protocol/core_codec.hpp>
#include <QCoreApplication>
#include <QVariantList>
#include <cmath>

namespace drivelink::gui {
namespace {
QString tr(const char *text) { return QCoreApplication::translate("Ota", text); }
using Phase=OtaJob::Phase;
// Rows of the dialog (G3 frames), in order.
enum Step { Disarmed, Write, Verify, Reboot, Reconnect, Confirm, StepCount };
int stepOf(Phase phase) {
    switch (phase) {
    case Phase::Writing: return Write;
    case Phase::Verifying: return Verify;
    case Phase::Rebooting: return Reboot;
    case Phase::Reconnecting: return Reconnect;
    case Phase::Confirming: return Confirm;
    default: return StepCount;
    }
}
QVariantMap step(const QString &label,const char *state,const QString &detail={}) {
    return {{"label",label},{"state",QString::fromLatin1(state)},{"detail",detail}};
}
QString slotName(int slot) { return QStringLiteral("ota_%1").arg(slot); }
QString stageName(uint8_t stage) {
    static const char *names[]={"none","info","begin","write","read","finish","select","abort","confirm"};
    return stage<9?QString::fromLatin1(names[stage]):QString::number(stage);
}
}

bool OtaJob::active() const {
    switch (phase) {
    case Phase::Writing: case Phase::Verifying: case Phase::Rebooting: case Phase::Reconnecting: case Phase::Confirming:
        return true;
    default:
        return false;
    }
}
QString otaPhaseName(Phase phase) {
    static const char *names[]={"writing","verifying","rebooting","reconnecting","confirming","confirmed",
                                "unconfirmed","rolledBack","aborted","failed"};
    return QString::fromLatin1(names[int(phase)]);
}
QString heldBackMessage(const std::vector<OtaHold> &holds) {
    QStringList lost;
    for (const auto hold:holds) {
        switch (hold) {
        case OtaHold::LayoutInvalid: lost<<tr("The new build invalidated the saved layout.");break;
        case OtaHold::ConfigLost: lost<<tr("The new build could not load the saved configuration and runs the factory layout.");break;
        case OtaHold::ModuleFailed: lost<<tr("A module that ran before the update fails in the new build.");break;
        }
    }
    lost<<tr("So it was not confirmed automatically. Inspect diagnostics, then confirm it yourself to keep it or roll back.");
    return lost.join(QLatin1Char(' '));
}
QString shortDigest(const protocol::Sha256Digest &digest) {
    const auto text=QString::fromStdString(hex(digest));
    return text.left(4)+QStringLiteral("…")+text.right(4);
}
QString byteSize(uint64_t bytes) {
    if (bytes>=uint64_t{1024}*1024) { return QStringLiteral("%1 MB").arg(double(bytes)/(1024.0*1024.0),0,'f',2); }
    if (bytes>=1024) { return QStringLiteral("%1 KB").arg((bytes+512)/1024); }
    return QStringLiteral("%1 B").arg(bytes);
}

namespace {
// What the parts of the view share: the names, and how far the update got.
struct Progress {
    uint32_t size=0;
    QString version,previous;
    // An explicit roll back is the expected outcome: only CONFIRM stays unsent.
    bool chosen=false;
    // The row a terminal phase stopped at, and whether it failed there.
    int current=StepCount;
    bool stopped=false;
};
Progress progressOf(const OtaJob &job) {
    Progress p;
    p.size=job.image?uint32_t(job.image->bytes.size()):0U;
    p.version=job.image?QString::fromStdString(job.image->version):QString();
    p.previous=job.previousVersion;
    p.chosen=job.phase==Phase::RolledBack && job.rollback;
    p.current=job.active()?stepOf(job.phase):job.phase==Phase::Confirmed || job.phase==Phase::Unconfirmed?StepCount
             :job.phase==Phase::RolledBack?int(p.chosen?Confirm:Reconnect):stepOf(job.failedAt);
    p.stopped=job.phase==Phase::Failed || job.phase==Phase::Aborted || (job.phase==Phase::RolledBack && !p.chosen);
    return p;
}
const char *stepState(const OtaJob &job,const Progress &p,int row) {
    if (row<p.current) { return "pass"; }
    if (row==p.current) { return p.stopped?"fail":job.active()?"active":"pending"; }
    if (job.phase==Phase::RolledBack && row==Confirm) { return p.chosen?"pending":"fail"; }
    return "pending";
}
QString writeDetail(const OtaJob &job,const Progress &p) {
    QString detail=job.phase==Phase::Writing?tr("%1 of %2").arg(byteSize(job.offset),byteSize(p.size)):byteSize(p.size);
    if (job.retries) {
        detail+=QStringLiteral(" · ")+(job.retries==1?tr("1 chunk retried"):tr("%1 chunks retried").arg(job.retries));
    }
    return detail;
}
QString rebootDetail(const OtaJob &job) {
    QString detail;
    if (job.rebootAt.isValid()) { detail=job.rebootAt.toLocalTime().toString(QStringLiteral("HH:mm:ss")); }
    if (job.rebootUncertain) { detail+=(detail.isEmpty()?QString():QStringLiteral(" · "))+tr("no reply, not repeated"); }
    return detail;
}
QString reconnectDetail(const OtaJob &job,const Progress &p) {
    if (job.phase==Phase::RolledBack) {
        return job.resetReason.isEmpty() || p.chosen?tr("%1 runs again").arg(p.previous)
                                                    :tr("%1 reset (%2)").arg(p.version,job.resetReason);
    }
    if (p.current>Reconnect) { return tr("%1 · core v%2").arg(p.version).arg(int(protocol::core_wire::kVersion)); }
    return {};
}
QString heldBackDetail(OtaHold hold) {
    switch (hold) {
    case OtaHold::LayoutInvalid: return tr("held back: saved layout invalid");
    case OtaHold::ConfigLost: return tr("held back: saved configuration not loaded");
    case OtaHold::ModuleFailed: return tr("held back: a module fails that ran before");
    }
    return {};
}
QString confirmDetail(const OtaJob &job,const Progress &p) {
    switch (job.phase) {
    case Phase::Confirming: return tr("sending CONFIRM");
    case Phase::Confirmed: return tr("confirmed");
    case Phase::Unconfirmed:
        return !job.holds.empty()?heldBackDetail(job.holds.front())
                                :job.confirm?tr("uncertain: check and confirm"):tr("not sent: installed without confirming");
    case Phase::RolledBack: return tr("not sent · rolled back");
    default: return job.confirm?tr("automatic once %1 answers").arg(p.version):tr("skipped: install without confirming");
    }
}
QVariantList otaSteps(const OtaJob &job,const Progress &p) {
    const QString target=job.started?slotName(1-job.candidate.previous_slot):tr("the inactive slot");
    const auto state=[&](int row) { return stepState(job,p,row); };
    QVariantList steps;
    steps<<step(tr("Device disarmed"),"pass",job.active()?tr("ARM is refused until the update ends"):QString());
    steps<<step(tr("Writing to %1").arg(target),state(Write),writeDetail(job,p));
    steps<<step(tr("Verify SHA-256"),state(Verify),
                p.current>Verify && job.image?tr("%1 matches").arg(shortDigest(job.image->sha256)):QString());
    steps<<step(job.rollback?tr("Reboot to roll back"):tr("Reboot"),state(Reboot),rebootDetail(job));
    steps<<step(tr("Reconnect and check the version"),state(Reconnect),reconnectDetail(job,p));
    steps<<step(tr("Confirm the image"),job.phase==Phase::Unconfirmed?"pending":state(Confirm),confirmDetail(job,p));
    return steps;
}
QString otaVersions(const OtaJob &job,const Progress &p,const QString &runningVersion) {
    switch (job.phase) {
    case Phase::Confirmed: return tr("running %1 · previous %2").arg(p.version,p.previous);
    case Phase::Unconfirmed: case Phase::Confirming: return tr("running %1 (not confirmed) · previous %2").arg(p.version,p.previous);
    case Phase::RolledBack: return tr("running %1 · image %2 not confirmed").arg(p.previous,p.version);
    default: return tr("running %1 → image %2").arg(runningVersion.isEmpty()?p.previous:runningVersion,p.version);
    }
}
// The title, the headline and the note of a phase, and the bar while it runs.
struct Texts {
    QString title=tr("Update firmware"),headline,note,tone=QStringLiteral("info");
    double progress=-1;
    QString progressLabel;
};
Texts runningTexts(const OtaJob &job,const Progress &p) {
    Texts t;
    switch (job.phase) {
    case Phase::Writing:
        t.progress=p.size?double(job.offset)/p.size:0;t.progressLabel=tr("Writing firmware");
        t.note=tr("Flash writes can delay the loops, so overruns may rise while writing. They stop when the write ends.");break;
    case Phase::Verifying:
        t.progress=1;t.progressLabel=tr("The device checks the SHA-256 and the image");
        t.note=tr("Nothing changes until the reboot; Abort still leaves %1 running.").arg(p.previous);break;
    default:
        t.progress=job.phase==Phase::Confirming?0.5:0.25;
        t.progressLabel=job.phase==Phase::Confirming?tr("Confirming %1").arg(p.version):tr("Waiting for %1").arg(p.version);
        t.note=job.rollback?tr("The unconfirmed image is not booted again; the bootloader returns to the previous build.")
                           :tr("Until the device accepts CONFIRM, any reset rolls it back to %1. Stay connected for a moment.").arg(p.previous);
        break;
    }
    return t;
}
Texts endedTexts(const OtaJob &job,const Progress &p,const QVariantList &steps) {
    Texts t;
    switch (job.phase) {
    case Phase::Confirmed:
        t.title=tr("Firmware updated");t.tone=QStringLiteral("ok");
        t.headline=tr("%1 is confirmed").arg(p.version);
        t.note=tr("It stays installed after resets. %1 remains in the other slot until the next update.").arg(p.previous);break;
    case Phase::Unconfirmed:
        t.title=tr("Firmware not confirmed");t.tone=QStringLiteral("pending");
        t.headline=tr("%1 runs unconfirmed").arg(p.version);
        t.note=job.message.isEmpty()?tr("ARM stays refused until it is confirmed. Any reset rolls back to %1.").arg(p.previous):job.message;break;
    case Phase::RolledBack:
        t.title=tr("Update rolled back");t.tone=p.chosen?QStringLiteral("pending"):QStringLiteral("fault");
        t.headline=tr("Rolled back to %1 · %2 was never confirmed.").arg(p.previous,p.version);
        t.note=job.rollback?tr("You rolled the update back. The saved configuration is untouched.")
                           :tr("The configuration in flash is untouched. Report the problem with the details below, or try another image.");
        break;
    case Phase::Aborted:
        t.title=tr("Update aborted");t.tone=QStringLiteral("pending");
        t.headline=tr("%1 keeps running").arg(p.previous);t.note=job.message;break;
    case Phase::Failed:
        t.title=tr("Update failed");t.tone=QStringLiteral("fault");
        t.headline=tr("Stopped at: %1").arg(steps.value(p.current<StepCount?p.current:Confirm).toMap().value("label").toString());
        t.note=job.message;break;
    default: break;
    }
    return t;
}
QString otaExplanation(const OtaJob &job,const Progress &p) {
    if (job.phase!=Phase::RolledBack || job.rollback) { return {}; }
    QString explanation=tr("%1 did not stay running before it was confirmed, so the bootloader went back to %2.").arg(p.version,p.previous);
    if (!job.resetReason.isEmpty()) { explanation+=QStringLiteral(" ")+tr("Last reset: %1.").arg(job.resetReason); }
    return explanation;
}
QString otaDetails(const OtaJob &job,const Progress &p) {
    if (!job.image) { return {}; }
    QString details=tr("Image %1 (%2), version %3, project %4, built %5 %6, ELF %7, SHA-256 %8").arg(job.fileName,byteSize(p.size),p.version,
        QString::fromStdString(job.image->project),QString::fromStdString(job.image->date),QString::fromStdString(job.image->time),
        QString::fromStdString(hex(job.image->elf_sha256)),QString::fromStdString(hex(job.image->sha256)));
    details+=tr("\nDevice %1, previous %2 (build %3), result %4").arg(job.deviceId,p.previous,job.previousBuild,otaPhaseName(job.phase));
    if (!job.message.isEmpty()) { details+=QStringLiteral("\n")+job.message; }
    if (!job.resetReason.isEmpty()) { details+=tr("\nReset reason: %1").arg(job.resetReason); }
    return details;
}
}

QVariantMap otaView(const OtaJob &job,const QString &runningVersion) {
    const auto p=progressOf(job);
    const auto steps=otaSteps(job,p);
    const auto t=job.active()?runningTexts(job,p):endedTexts(job,p,steps);
    return {{"visible",true},{"phase",otaPhaseName(job.phase)},{"active",job.active()},{"title",t.title},
            {"headline",t.headline},{"explanation",otaExplanation(job,p)},{"tone",t.tone},
            {"fileName",job.fileName},{"size",byteSize(p.size)},{"versions",otaVersions(job,p,runningVersion)},
            {"sha",job.image?shortDigest(job.image->sha256):QString()},{"steps",steps},
            {"progress",t.progress},{"progressLabel",t.progressLabel},{"percent",t.progress<0?0:int(std::lround(t.progress*100))},
            {"note",t.note},{"details",otaDetails(job,p)},{"confirm",job.confirm},
            {"canAbort",(job.phase==Phase::Writing || job.phase==Phase::Verifying) && !job.cancelRequested},
            {"canClose",job.terminal()},
            {"canConfirm",job.phase==Phase::Unconfirmed},{"canRollBack",job.phase==Phase::Unconfirmed},
            {"canCopy",job.phase==Phase::RolledBack || job.phase==Phase::Failed}};
}

QVariantMap firmwareView(const FirmwareFacts &f) {
    QVariantMap map{{"version",f.version},{"buildId",f.buildId},{"lastUpdate",f.lastUpdate},
                    {"updateBlocked",f.updateBlocked},{"known",f.status.has_value()}};
    QString running=f.version,slotText,state,note;
    bool pending=false,canAbort=false;
    if (f.status) {
        const auto &s=*f.status;pending=s.pending_confirm;
        // An unconfirmed build is named exactly: confirm only the one meant.
        running+=pending?tr(" · build %1 · not confirmed").arg(f.buildId):tr(" · confirmed");
        const int other=1-s.running_slot;
        slotText=tr("%1 (running) · %2").arg(slotName(s.running_slot),slotName(other));
        if (s.boot_slot!=s.running_slot) { slotText+=tr(" (boots next)"); }
        if (s.capacity) { slotText+=tr(" · %1 each").arg(byteSize(s.capacity)); }
        switch (s.state) {
        case 1: state=tr("An unfinished upload: %1 of %2").arg(byteSize(s.offset),byteSize(s.size));break;
        case 2: state=tr("A prepared update waits (%1); a reboot would install it unchecked").arg(byteSize(s.size));break;
        case 3: state=tr("The last update failed at %1 (error %2)").arg(stageName(s.stage)).arg(s.backend_error);break;
        default: break;
        }
        canAbort=s.state>=1 && s.state<=3 && s.boot_slot==s.running_slot && !pending;
        if (pending) {
            note=tr("ARM is refused until the running build is confirmed or rolled back.");
            if (f.layoutInvalid) {
                note+=QStringLiteral(" ")+tr("The running build invalidated the saved layout; inspect diagnostics before confirming, or roll back.");
            }
            if (!f.knownCandidate) {
                note+=QStringLiteral(" ")+tr("This window did not install it, so its identity cannot be checked: confirm only the build you meant to install.");
            }
        }
    }
    const QVariantMap more{{"running",running},{"slots",slotText},{"state",state},{"note",note},{"pending",pending},
                {"canConfirm",pending},{"canRollBack",pending},{"canAbort",canAbort},
                {"confirmBlocked",pending?f.actionBlocked:QString()},{"abortBlocked",canAbort?f.actionBlocked:QString()}};
    map.insert(more);
    return map;
}
} // namespace drivelink::gui
