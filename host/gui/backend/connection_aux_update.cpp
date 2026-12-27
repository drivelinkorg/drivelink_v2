// Aux controller update for LocalConnection: the "Update aux" dialog and the
// Aux page's list and update card. The library runs the whole update
// (drivelink/aux_update.hpp) and ABORTs it on a cancel or an error. This file
// keeps the GUI's rules: nothing arms, reboots or changes the configuration
// while an update is active, whoever started it, and one that another host
// left goes on only with its own image or is aborted by the user. A ROM
// recovery that the CLI left is only aborted.
#include "connection_internal.hpp"
#include <QFileInfo>
#include <QPointer>

namespace drivelink::gui {
namespace au=protocol::aux_update;
using Phase=AuxUpdateJob::Phase;
namespace {
constexpr qint64 kAbortMs=10000; // the loop lets go of an aborted update well within this
}

std::vector<InstanceKey> LocalConnection::auxNodeKeys(bool staged) const {
    const auto &catalogue=hardwareCatalogue();
    return m_snapshot && catalogue?auxNodes(*catalogue,*m_snapshot,staged):std::vector<InstanceKey>{};
}
bool LocalConnection::auxUnfinished() const {
    return !auxJobActive() && m_auxStatus && au::isActive(m_auxStatus->state);
}
QString LocalConnection::auxHold() const {
    if(auxJobActive()) {return tr("An aux controller update is in progress");}
    if(!auxUnfinished() || !m_auxStatus) {return {};}
    if(auxIsRecovery(*m_auxStatus)) {
        return m_auxAborting.isValid()?tr("An aux controller recovery is being aborted")
            :tr("An aux controller recovery is unfinished: abort it on the Aux page");
    }
    return m_auxAborting.isValid()?tr("An aux controller update is being aborted")
        :tr("An aux controller update is unfinished: continue or abort it on the Aux page");
}
QString LocalConnection::auxActionBlocked() const {
    if(auxJobActive() || (m_auxAborting.isValid() && auxUnfinished())) {return auxHold();}
    if(const auto why=soleUseBlocked(deviceBusy());!why.isEmpty()) {return why;}
    if(safeMode()) {return tr("Not available in safe mode");}
    if(!m_auxStatus) {return tr("Reading the update state");}
    return {};
}
QString LocalConnection::auxUpdateBlocked(InstanceKey node,const AuxImage *image) const {
    if(const auto why=auxActionBlocked();!why.isEmpty()) {return why;}
    if(linkTrialActive()) {return tr("Serial link is on trial: confirm it or wait for it to revert");}
    if(m_otaStatus && m_otaStatus->state!=0) {return tr("Abort the unfinished firmware update of the main controller first");}
    if(auxUnfinished() && m_auxStatus) {
        if(auxIsRecovery(*m_auxStatus)) {return tr("Abort the unfinished recovery first");}
        const au::NodeRef ref{node.first,node.second};
        if(!image || !(m_auxStatus->node==ref) || m_auxStatus->sha256!=image->sha256) {return tr("Continue or abort the unfinished update first");}
    }
    return {};
}

QVariantMap LocalConnection::auxUpdate() const {
    if(!m_auxJob) {return {};}
    auto view=auxUpdateView(*m_auxJob);
    const auto &job=*m_auxJob;
    view["retryBlocked"]=job.active()?QString():ready() && deviceId()!=job.deviceId?tr("Another device is connected")
        :auxUpdateBlocked({job.node.type,job.node.instance},job.image.get());
    return view;
}
QVariantMap LocalConnection::auxControllers() const {
    AuxCardFacts facts;
    facts.snapshot=m_snapshot;facts.nodes=auxNodeKeys(true);facts.status=m_auxStatus;
    facts.own=auxJobActive();facts.aborting=m_auxAborting.isValid();
    if(!auxNodeKeys().empty()) {
        facts.updateBlocked=auxUpdateBlocked({},nullptr);facts.actionBlocked=auxActionBlocked();
    }
    return auxCardView(facts);
}

QVariantMap LocalConnection::inspectAuxImage(const QString &key,const QString &fileOrUrl) {
    m_auxImage.reset();m_auxFile.clear();
    const auto target=[this,key]() -> std::optional<InstanceKey> {
        for(const auto &node:auxNodeKeys()) {
            if(key==QStringLiteral("%1:%2").arg(node.first).arg(node.second)) {return node;}
        }
        return std::nullopt;
    };
    const auto blocked=[this,target]() -> QString {
        const auto node=target();
        if(!node) {return ready()?tr("This aux controller is no longer in the running layout"):auxActionBlocked();}
        // The image that goes on with this aux's unfinished update is checked by auxImageView.
        const bool resumes=auxUnfinished() && !auxIsRecovery(*m_auxStatus) && m_auxStatus->node==au::NodeRef{node->first,node->second};
        return resumes?auxActionBlocked():auxUpdateBlocked(*node,nullptr);
    };
    return readImage<AuxImage>(fileOrUrl,&loadAuxImage,blocked,
        [this,target](std::shared_ptr<const AuxImage> image,const QString &path) {
        const auto node=*target();const auto fileName=QFileInfo(path).fileName();
        const auto view=auxImageView(*image,fileName,QString::fromStdString(m_snapshot->configured.at(node).instance.label),
            m_snapshot->info,auxUnfinished()?m_auxStatus:std::nullopt);
        if(view["ok"].toBool()) {m_auxImage=std::move(image);m_auxFile=fileName;m_auxNode=node;}
        return view;
    },&Connection::auxImageInspected);
}

void LocalConnection::startAuxUpdate(bool allowMismatch) {
    const bool chosen=m_auxImage && m_snapshot && m_snapshot->configured.contains(m_auxNode);
    const bool mismatch=chosen && !auxVersionMatches(*m_auxImage,m_snapshot->info);
    auto why=chosen?auxUpdateBlocked(m_auxNode,m_auxImage.get()):tr("Choose an image first");
    if(why.isEmpty() && mismatch && !allowMismatch) {why=tr("The image's version differs from the main controller's");}
    if(!why.isEmpty()) {report(Error(ErrorKind::Usage,why.toStdString()));return;}
    AuxUpdateJob job;job.image=m_auxImage;job.fileName=m_auxFile;job.node={m_auxNode.first,m_auxNode.second};
    job.label=QString::fromStdString(m_snapshot->configured.at(m_auxNode).instance.label);job.deviceId=deviceId();
    job.mainVersion=QString::fromStdString(m_snapshot->info.firmware_version);
    job.mismatch=mismatch;
    job.erased=auxUnfinished() && m_auxStatus && m_auxStatus->state>=AuxUpdateState::Erasing; // it goes on with that one
    runAuxUpdate(std::move(job));
}
void LocalConnection::retryAuxUpdate() {
    if(!m_auxJob || m_auxJob->active()) {return;}
    if(const auto why=auxUpdate()["retryBlocked"].toString();!why.isEmpty()) {report(Error(ErrorKind::Usage,why.toStdString()));return;}
    // The same request; the main's version can't have changed without a new connection.
    AuxUpdateJob job;const auto &last=*m_auxJob;
    job.image=last.image;job.fileName=last.fileName;job.label=last.label;job.node=last.node;
    job.deviceId=last.deviceId;job.mainVersion=last.mainVersion;job.mismatch=last.mismatch;
    job.erased=last.erased && last.reached!=AuxUpdateState::Starting; // from there on it has the new app
    runAuxUpdate(std::move(job));
}
void LocalConnection::runAuxUpdate(AuxUpdateJob job) {
    auto c=m_context;auto session=c->getSession();
    const auto image=job.image;const auto node=job.node;const bool mismatch=job.mismatch;
    m_auxJob=std::move(job);m_auxCancel=std::make_shared<std::atomic<bool>>(false);
    const auto run=++m_auxRun;const auto cancel=m_auxCancel;const auto pause=m_auxPause;
    const auto queue=m_dispatch;const QPointer<LocalConnection> self(this);
    emit changed();
    auto finish=[self,c,run,cancel](std::expected<AuxUpdateStatus,Error> result) {
        if(!self || !self->current(c) || self->m_auxRun!=run || !self->auxJobActive()) {return;}
        auto &ended=*self->m_auxJob;
        if(result) {ended.note(*result);ended.phase=Phase::Done;}
        else {
            const bool aborted=cancel->load() && result.error().kind==ErrorKind::Usage;
            ended.phase=aborted?Phase::Aborted:Phase::Failed;
            if(!aborted) {
                ended.message=auxFailureText(result.error(),ended.status);
                emit self->notification(tr("Update of %1 failed: %2").arg(ended.label,ended.message),2);
            }
            ended.unconfirmed=result.error().outcome_unknown;
            // The library sent ABORT, unless the device had ended it or never
            // began it: STATUS turns inactive once the loop has let go.
            if(au::isActive(ended.status.state) && !ended.unconfirmed) {self->m_auxAborting.start();}
        }
        // Until STATUS is read again: still active when it was aborted, and
        // unknown when this update never had one.
        self->m_auxStatus.reset();
        if(ended.status.state!=AuxUpdateState::Idle) {self->m_auxStatus=ended.status;}
        self->readAuxStatus();
        emit self->changed();
    };
    try {
        session->async<AuxUpdateStatus>([session,c,image,node,mismatch,cancel,pause,queue,self,run] {
            Client client(*session);AuxUpdateStatus shown;
            return drivelink::auxUpdate(client,node,*image,{.allow_version_mismatch=mismatch},[&](const AuxUpdateStatus &status) {
                auto percent=[](const AuxUpdateStatus &s) {return s.size?int(uint64_t(s.programmed)*100/s.size):0;};
                if(status.state!=shown.state || status.erase_done!=shown.erase_done || percent(status)!=percent(shown)) {
                    shown=status;
                    post(queue,[self,c,run,status] {
                        if(!self || !self->current(c) || self->m_auxRun!=run || !self->auxJobActive()) {return;}
                        self->m_auxJob->note(status);emit self->changed();
                    });
                }
                // Ended already: a cancel now would clear the result.
                if(!au::isActive(status.state)) {return true;}
                return updateGoesOn(*pause,status.state==AuxUpdateState::Receiving?percent(status):-1,
                    [&] {return cancel->load() || c->retired;});
            });
        },finish);
    } catch(const Error &e) {finish(std::unexpected(e));}
}
void LocalConnection::abortAuxUpdate() {
    if(!m_auxJob || !m_auxJob->active()) {return;}
    m_auxJob->cancelRequested=true;m_auxCancel->store(true);emit changed();
}
void LocalConnection::closeAuxUpdate() {
    if(!m_auxJob || m_auxJob->active()) {return;}
    m_auxJob.reset();emit changed();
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
    if(!c || m_auxStatusPending || auxJobActive() || !ready() || auxNodeKeys().empty()) {return;}
    auto session=c->getSession();
    m_auxStatusPending=true;m_auxStatusSerial=m_connectionSerial;m_auxStatusGeneration=m_snapshot->generation;
    const QPointer<LocalConnection> self(this);
    auto done=[self,c](std::expected<AuxUpdateStatus,Error> result) {
        if(!self || !self->current(c)) {return;}
        self->m_auxStatusPending=false;
        if(self->auxJobActive()) {return;} // read before this window's update began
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
// The connection closed: under a running update nothing is known to be aborted.
void LocalConnection::auxInterrupted(const QString &why) {
    m_auxAborting.invalidate();
    if(m_auxJob && m_auxJob->active()) {
        m_auxCancel->store(true);
        m_auxJob->phase=Phase::Failed;m_auxJob->interrupted=true;m_auxJob->message=why;
    } else if(m_auxJob && m_auxJob->phase==Phase::Aborted && m_auxJob->cancelRequested && !m_auxJob->unconfirmed && !m_linkLost) {
        m_auxJob.reset(); // aborted by this close, or before it
    }
}
} // namespace drivelink::gui
