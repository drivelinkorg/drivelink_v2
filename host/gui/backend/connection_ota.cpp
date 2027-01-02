// The state of the main controller's firmware update for LocalConnection: the Device page's Firmware card, and the explicit
// Confirm, Roll back and Abort. host/update installs firmware (the Firmware page). REBOOT is sent once and never repeated
// (the reboot expectation and its reconnect window are the ones every reboot uses).
#include "connection_internal.hpp"
#include <QClipboard>
#include <QGuiApplication>
#include <QPointer>

namespace drivelink::gui {
namespace {
QString when(const QDateTime &time) { return time.toLocalTime().toString(QStringLiteral("d MMM HH:mm")); }
}

void Connection::copyToClipboard(const QString &text) const {
    if(auto *clipboard=QGuiApplication::clipboard()) {clipboard->setText(text);}
}
void LocalConnection::noteUpdate(const QString &id,const QString &before,const QString &version,bool wentBack) {
    const auto at=when(QDateTime::currentDateTimeUtc());
    m_recent.recordUpdate(id,wentBack?tr("%1 · %2 rolled back to %3").arg(at,version,before):tr("%1 · %2 → %3").arg(at,before,version));
}
QVariantMap LocalConnection::firmware() const {
    FirmwareFacts facts;
    if(m_snapshot) {
        facts.version=QString::fromStdString(m_snapshot->info.firmware_version);
        facts.buildId=QString::fromStdString(m_snapshot->info.build_id);
    }
    facts.status=m_otaStatus;facts.lastUpdate=m_recent.lastUpdate(deviceId());
    facts.actionBlocked=firmwareActionBlocked();
    facts.layoutInvalid=m_snapshot && m_snapshot->info.layoutInvalid();
    return firmwareView(facts);
}
QString LocalConnection::soleUseBlocked(const QString &common) const {
    if(!common.isEmpty()) {return common;}
    // Plant identification writes its mode back first.
    if((m_tuneRun && m_tuneRun->identify) || m_modeRestore) {return tr("Wait for plant identification to write the mode back");}
    if(armState()==1 || m_arming) {return tr("Not allowed while armed; disarm first");}
    if(m_expectReboot) {return tr("The device is rebooting");}
    // Both kinds of update are exclusive through an agent.
    return exclusiveBlocked();
}
QString LocalConnection::firmwareActionBlocked() const {
    if(const auto why=soleUseBlocked(commonBlock());!why.isEmpty()) {return why;}
    if(m_otaStatusPending || !m_otaStatus) {return tr("Reading the update state");}
    return {};
}
QString LocalConnection::updateBlocked() const {
    if(const auto why=firmwareActionBlocked();!why.isEmpty()) {return why;}
    if(linkTrialActive()) {return tr("Serial link is on trial: confirm it or wait for it to revert");}
    if(linkChangeStaged()) {return tr("Save and reboot to apply the pending link change first");}
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): firmwareActionBlocked() above refuses without a status
    const auto &status=*m_otaStatus;
    if(status.pending_confirm) {return tr("Confirm or roll back the running build first");}
    if(status.state!=0) {return tr("Abort the unfinished update first");}
    return {};
}

void LocalConnection::readOtaStatus() {
    auto c=m_context;if(!c || m_otaStatusPending || !ready()) {return;}
    auto session=c->getSession();if(!session) {return;}
    m_otaStatusPending=true;m_otaStatusSerial=m_connectionSerial;m_otaStatusGeneration=m_snapshot->generation;
    const QPointer<LocalConnection> self(this);
    try {
        Client(*session).async([](Client &client){return client.otaStatus();},[self,c](std::expected<OtaStatus,Error> result) {
            if(!self || !self->current(c)) {return;}
            self->m_otaStatusPending=false;
            if(result) {self->m_otaStatus=*result;self->m_otaStatusFailed=false;}
            else {
                // Unknown state: reboots stay blocked (a Ready image would be
                // committed unchecked). Report once; read again in 2 s.
                self->m_otaStatus.reset();
                if(!self->m_otaStatusFailed) {self->report(result.error());}
                self->m_otaStatusFailed=true;
                const auto serial=self->m_connectionSerial;
                QTimer::singleShot(2000,self,[self,serial] {
                    if(self && self->m_connectionSerial==serial && !self->m_otaStatus) {self->m_otaStatusSerial=0;self->otaRefresh();emit self->changed();}
                });
            }
            emit self->changed();
        });
    } catch(const Error &e) {
        m_otaStatusPending=false;m_otaStatusSerial=0;
        if(!m_otaStatusFailed) {report(e);}
        m_otaStatusFailed=true;
    }
}

// The single REBOOT of an explicit roll back. Intent (the expectation) precedes
// sending, as for every reboot: a link that drops after the reply leads to a
// reconnect, never to a second REBOOT.
void LocalConnection::rollBackFirmware() {
    if(!unconfirmedBuildChoice()) {return;}
    auto c=m_context;const auto &info=m_snapshot->info;
    m_expectReboot=true;m_rebootCause=tr("Roll back firmware update");
    m_rebootAllowanceMs=int(otaInstallAllowance(info.platform).count());
    m_rollBack=RollBack{deviceId(),QString::fromStdString(info.firmware_version),info.build_id,m_connectionSerial,m_snapshot->generation};
    c->savedBeforeReboot=false;
    m_configAction=QStringLiteral("firmwareReboot");
    emit changed();
    const QPointer<LocalConnection> self(this);
    const auto refused=[self](const Error &e) { // or unsent: no reboot happened
        self->m_configAction.clear();self->m_rollBack.reset();
        self->clearRebootExpectation();self->report(e);
    };
    try {
        Client(*c->getSession()).async([](Client &client){return requestOtaReboot(client);},[self,c,refused](std::expected<OtaReboot,Error> result) {
            if(!self || !self->current(c)) {return;}
            if(!result) {refused(result.error());self->readOtaStatus();return;}
            self->m_configAction.clear();
            self->m_rebootElapsed.start();
            if(*result==OtaReboot::Uncertain) {
                emit self->notification(tr("No reply to the reboot request; it is not repeated. Waiting for the device."),0);
            }
            self->otaRefresh();emit self->changed();
        });
    } catch(const Error &e) {refused(e);}
}

// Called after every refresh: keeps OTA STATUS current per connection and boot.
void LocalConnection::otaRefresh() {
    if(!ready()) {return;}
    if(m_otaStatusSerial!=m_connectionSerial || m_otaStatusGeneration!=m_snapshot->generation) {m_otaStatus.reset();readOtaStatus();}
    // Back after a roll back: a new link, or a Boot on the same one.
    if(m_rollBack && (m_connectionSerial!=m_rollBack->serial || m_snapshot->generation!=m_rollBack->generation)) {
        const auto before=*m_rollBack;
        m_rollBack.reset();
        const auto now=QString::fromStdString(m_snapshot->info.firmware_version);
        if(deviceId()==before.device && m_snapshot->info.build_id!=before.build) {noteUpdate(before.device,now,before.version,true);}
    }
}

bool LocalConnection::unconfirmedBuildChoice() {
    if(const auto why=firmwareActionBlocked();!why.isEmpty() || !m_otaStatus || !m_otaStatus->pending_confirm) {
        report(Error(ErrorKind::Usage,(why.isEmpty()?tr("No unconfirmed build is running"):why).toStdString()));return false;
    }
    return true;
}
// The user's explicit CONFIRM of the running build, like `ota-confirm`. Sent once.
void LocalConnection::confirmFirmware() {
    if(!unconfirmedBuildChoice()) {return;}
    runOtaAction(QStringLiteral("confirmFirmware"),[](Client &client){(void)client.otaConfirm();return client.otaStatus();},
        [](const OtaStatus &status){return status.pending_confirm?QString():tr("Firmware confirmed");});
}
void LocalConnection::abortPreparedUpdate() {
    if(const auto why=firmwareActionBlocked();!why.isEmpty()) {report(Error(ErrorKind::Usage,why.toStdString()));return;}
    runOtaAction(QStringLiteral("abortUpdate"),[](Client &client){(void)client.otaAbort();return client.otaStatus();},
        [](const OtaStatus &){return tr("Prepared update aborted");});
}
// One request with the STATUS after it; `said` is the notification, or empty.
void LocalConnection::runOtaAction(const QString &name,std::function<OtaStatus(Client &)> request,std::function<QString(const OtaStatus &)> said) {
    auto c=m_context;const QPointer<LocalConnection> self(this);
    m_configAction=name;emit changed();
    try {
        Client(*c->getSession()).async(std::move(request),[self,c,said=std::move(said)](std::expected<OtaStatus,Error> result) {
            if(!self || !self->current(c)) {return;}
            self->m_configAction.clear();
            if(result) {
                self->m_otaStatus=*result;
                if(const auto text=said(*result);!text.isEmpty()) {emit self->notification(text,1);}
            } else {self->report(result.error());self->readOtaStatus();}
            emit self->changed();
        });
    } catch(const Error &e) {m_configAction.clear();report(e);}
}
} // namespace drivelink::gui
