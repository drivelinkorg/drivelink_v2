// The state of an aux controller's update for LocalConnection: the Aux page's list and card. host/update installs firmware
// (the Firmware page). Nothing arms, reboots or changes the configuration while an update is active, whoever started it.
// One that was left unfinished, a ROM recovery too, is only aborted, and only by the user.
#include "connection_internal.hpp"
#include <QPointer>

namespace drivelink::gui {
namespace au=protocol::aux_update;
namespace {
constexpr qint64 kAbortMs=10000; // the loop lets go of an aborted update well within this
}

std::vector<InstanceKey> LocalConnection::auxNodeKeys(bool staged) const {
    const auto &catalogue=hardwareCatalogue();
    return m_snapshot && catalogue?auxNodes(*catalogue,*m_snapshot,staged):std::vector<InstanceKey>{};
}
bool LocalConnection::auxUnfinished() const {
    return m_auxStatus && au::isActive(m_auxStatus->state);
}
QString LocalConnection::auxHold() const {
    if(!m_auxStatus || !auxUnfinished()) {return {};}
    if(auxIsRecovery(*m_auxStatus)) {
        return m_auxAborting.isValid()?tr("An aux controller recovery is being aborted")
            :tr("An aux controller recovery is unfinished: abort it on the Aux page");
    }
    return m_auxAborting.isValid()?tr("An aux controller update is being aborted")
        :tr("An aux controller update is unfinished: abort it on the Aux page");
}
QString LocalConnection::auxActionBlocked() const {
    if(m_auxAborting.isValid() && auxUnfinished()) {return auxHold();}
    if(const auto why=soleUseBlocked(deviceBusy());!why.isEmpty()) {return why;}
    if(safeMode()) {return tr("Not available in safe mode");}
    if(!m_auxStatus) {return tr("Reading the update state");}
    return {};
}
QVariantMap LocalConnection::auxControllers() const {
    AuxCardFacts facts;
    facts.snapshot=m_snapshot;facts.nodes=auxNodeKeys(true);facts.status=m_auxStatus;
    facts.aborting=m_auxAborting.isValid();
    if(!auxNodeKeys().empty()) {
        facts.actionBlocked=auxActionBlocked();
    }
    return auxCardView(facts);
}

void LocalConnection::discardAuxUpdate() {
    const auto why=auxUnfinished()?auxActionBlocked():tr("No aux controller update is unfinished");
    if(!why.isEmpty()) {report(Error(ErrorKind::Usage,why.toStdString()));return;}
    auto c=m_context;auto session=c->getSession();const QPointer<LocalConnection> self(this);
    m_auxAborting.start();emit changed();
    try {
        Client(*session).async([](Client &client){client.auxUpdateAbort();return true;},[self,c](std::expected<bool,Error> result) {
            if(!self || !self->current(c)) {return;}
            if(!result) {self->m_auxAborting.invalidate();self->report(result.error());}
            self->readAuxStatus();emit self->changed();
        });
    } catch(const Error &e) {m_auxAborting.invalidate();report(e);}
}

void LocalConnection::readAuxStatus() {
    auto c=m_context;
    if(!c || m_auxStatusPending || !ready() || auxNodeKeys().empty()) {return;}
    auto session=c->getSession();
    m_auxStatusPending=true;m_auxStatusSerial=m_connectionSerial;m_auxStatusGeneration=m_snapshot->generation;
    const QPointer<LocalConnection> self(this);
    auto done=[self,c](std::expected<AuxUpdateStatus,Error> result) {
        if(!self || !self->current(c)) {return;}
        self->m_auxStatusPending=false;
        if(result) {
            self->m_auxStatus=*result;
            if(!au::isActive(result->state)) {self->m_auxAborting.invalidate();}
        } else {
            // Reported once; pollAuxStatus() reads it again. An update that was
            // active still blocks until a STATUS says that it ended.
            if(!self->auxUnfinished()) {self->m_auxStatus.reset();}
            if(!self->m_auxStatusFailed) {self->report(result.error());}
        }
        self->m_auxStatusFailed=!result;
        emit self->changed();
    };
    try {Client(*session).async([](Client &client){return client.auxUpdateStatus();},done);}
    catch(const Error &e) {done(std::unexpected(e));}
}
// After every refresh: STATUS once per connection and boot.
void LocalConnection::auxRefresh() {
    if(!ready() || (m_auxStatusSerial==m_connectionSerial && m_auxStatusGeneration==m_snapshot->generation)) {return;}
    m_auxStatus.reset();m_auxStatusFailed=false;m_auxAborting.invalidate();readAuxStatus();
}
// Every 100 ms. STATUS is read again each 2 s while someone else's update is
// active, while it is unknown or while the page is shown, and each 200 ms
// while an ABORT takes effect.
void LocalConnection::pollAuxStatus() {
    if(m_auxAborting.isValid() && m_auxAborting.elapsed()>kAbortMs) {m_auxAborting.invalidate();emit changed();}
    if(m_auxAborting.isValid()?m_pollTick%2==0
        :m_pollTick%20==0 && (auxUnfinished() || !m_auxStatus || m_page==QLatin1String("auxControllers"))) {readAuxStatus();}
}
} // namespace drivelink::gui
