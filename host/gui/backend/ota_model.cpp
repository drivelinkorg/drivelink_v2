#include "ota_model.hpp"
#include <QCoreApplication>

namespace drivelink::gui {
namespace {
QString tr(const char *text) { return QCoreApplication::translate("Ota", text); }
QString slotName(int slot) { return QStringLiteral("ota_%1").arg(slot); }
QString stageName(uint8_t stage) {
    static const char *names[]={"none","info","begin","write","read","finish","select","abort","confirm"};
    return stage<9?QString::fromLatin1(names[stage]):QString::number(stage);
}
}

QString byteSize(uint64_t bytes) {
    if (bytes>=uint64_t{1024}*1024) { return QStringLiteral("%1 MB").arg(double(bytes)/(1024.0*1024.0),0,'f',2); }
    if (bytes>=1024) { return QStringLiteral("%1 KB").arg((bytes+512)/1024); }
    return QStringLiteral("%1 B").arg(bytes);
}

QVariantMap firmwareView(const FirmwareFacts &f) {
    QVariantMap map{{"version",f.version},{"buildId",f.buildId},{"lastUpdate",f.lastUpdate},
                    {"known",f.status.has_value()}};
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
            note+=QStringLiteral(" ")+tr("Confirm only the build that you meant to install.");
        }
    }
    const QVariantMap more{{"running",running},{"slots",slotText},{"state",state},{"note",note},{"pending",pending},
                {"canConfirm",pending},{"canRollBack",pending},{"canAbort",canAbort},
                {"confirmBlocked",pending?f.actionBlocked:QString()},{"abortBlocked",canAbort?f.actionBlocked:QString()}};
    map.insert(more);
    return map;
}
} // namespace drivelink::gui
