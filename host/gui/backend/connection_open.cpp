// Opening a connection: the state of the last one is reset on the GUI thread, then a thread of
// its own opens the session, publishes it and loads the device. It posts each part to the GUI
// thread, which drops it when the connection is no longer the current one.
#include "connection_internal.hpp"
#include <drivelink/ota.hpp>
#include <drivelink/protocol/core_codec.hpp>
#include <QPointer>

namespace drivelink::gui {
// The opener thread. It holds copies only: the window can go while it runs.
struct LocalConnection::Opener {
    std::shared_ptr<Context> c;
    std::shared_ptr<GuiDispatch> queue;
    QPointer<LocalConnection> self;
    std::string address;
    int openBaud=0,hintBaud=0;
    bool reconnecting=false;
    std::optional<AgentHello> hello;

    void run() const;
private:
    SessionOptions options() const;
    std::shared_ptr<Session> openSession(const SessionOptions &options) const;
    void watchArming(Session &session,size_t pending) const;
    void publish(std::optional<drivelink::agent::HelloAccepted> accepted,int detectedBaud) const;
    void readDiagnostics(Client &client) const;
    void loadModel(Client &client) const;
    void fail(const Error &error) const;
};

void LocalConnection::open(const QString &endpoint,int baud,int lastBaud) {
    if(m_context || m_closing || endpoint.trimmed().isEmpty() || baud<0) {return;}
    // A new connection by the user ends any reboot follow-up of the last one.
    if(!m_reconnecting && !m_afterLoss) {
        clearRebootExpectation();clearLinkTrialState();m_previous.reset();m_notice.clear();m_staleSubs.clear();
        if(m_ota && m_ota->terminal()) {m_ota.reset();}
        if(!auxJobActive()) {m_auxJob.reset();}
    }
    m_auxStatus.reset();m_auxStatusPending=false;m_auxStatusFailed=false;m_auxAborting.invalidate();
    ++m_connectionSerial;m_otaStatus.reset();m_otaStatusPending=false;m_otaStatusFailed=false;
    auto c=std::make_shared<Context>();m_context=c;m_endpoint=endpoint.trimmed();
    chooseBaud(baud,lastBaud);
    Opener opener;opener.c=c;opener.queue=m_dispatch;opener.self=this;opener.address=m_endpoint.toStdString();
    // After a changed serial link the device answers at the trial's rate, or still at the old one.
    const bool linkChanged=m_linkExpectation && !m_agent && m_endpoint.startsWith(QLatin1String("serial://"));
    opener.hintBaud=linkChanged?int(m_linkExpectation->trial.baud):m_lastBaud;
    opener.openBaud=linkChanged?int(kBaudAuto):baud;
    opener.reconnecting=m_reconnecting;
    resetForOpen();
    if(m_agent) {
        opener.hello=AgentHello{m_agent->token.toStdString(),m_agent->device.toStdString(),m_clientName.toStdString(),
                                uint8_t(protocol::defs::AgentClientKind::Gui)};
    }
    emit changed();
    // Start after this GUI turn. Safety requests during opening are retained
    // until publication, including an Esc immediately after Connect.
    QTimer::singleShot(0,this,[this,opener=std::move(opener)] {
        if(!current(opener.c)) {return;}
        if(m_opener) {m_opener->wait();m_opener.reset();}
        m_opener.reset(QThread::create([opener] {opener.run();}));
        m_opener->start();
    });
}
void LocalConnection::chooseBaud(int baud,int lastBaud) {
    m_requestedBaud=baud;
    if(lastBaud>0) {m_lastBaud=lastBaud;}
    else if(baud>0) {m_lastBaud=baud;}
    else if(m_lastBaud<=0 && m_endpoint.startsWith(QLatin1String("serial://"))) {
        m_lastBaud=m_recent.onEndpoint(m_endpoint).value(QStringLiteral("baud")).toInt();
    }
    m_baud=baud>0?baud:m_lastBaud;
}
// What the last connection left in the window.
void LocalConnection::resetForOpen() {
    m_loading=true;m_linkLost=false;m_linkNotReachable=false;
    m_error.clear();m_mismatch.clear();m_blocked.clear();m_subsNote.clear();m_snapshot.reset();m_statusCounter.reset();
    m_auxDeclarations.clear();cancelHardwareAllocation();
    m_setupAttempted=false;m_subsAttempted=false;m_recorded=false;m_changesChecked=false;m_diag.reset();m_loadStep=0;
    m_observingArmed=false;m_explicitDisarmAcknowledged=false;
    m_disarmWhenOpened=false;
    m_loops.reset({});m_faults.reset({});
    // Remote state belongs to one connection; the opt-out of live-edit
    // questions too (G6).
    m_lease.clear();m_agentRecord={};m_clients.clear();m_historyEntries.clear();m_agentHistory.clear();
    m_agentClosing.clear();m_agentFailure.clear();m_liveEditOptOut=false;m_consentKey.clear();m_leasePending=false;m_clientsPending=false;
    m_clientsAgain=false;m_historyDone=false;m_liveEdit.reset(); // a hold of the last connection never outlives it
}

void LocalConnection::Opener::run() const {
    try {
        const auto wanted=options();
        const auto session=openSession(wanted);
        const int detectedBaud=int(session->baud());
        watchArming(*session,wanted.event_capacity);
        // Agent events (History, Lease) wait in the Session's own agent
        // queue from the Hello on; the GUI reads them there.
        const auto accepted=session->agentHello();
        {std::lock_guard lock(c->mutex);c->session=session;}
        if(c->retired) {session->close();return;}
        publish(accepted,detectedBaud);
        Client client(*session);
        readDiagnostics(client);
        loadModel(client);
    } catch(const std::exception &e) {
        const auto *typed=dynamic_cast<const Error *>(&e);
        fail(typed?*typed:Error(ErrorKind::Connection,e.what()));
    }
}
SessionOptions LocalConnection::Opener::options() const {
    SessionOptions options;options.dispatcher=[queue=queue](Task task){post(queue,std::move(task));};
    options.baud=unsigned(openBaud);
    options.last_baud=unsigned(std::max(0,hintBaud));
    // Keep reconnect attempts short while allowing a full baud-rate search (about 2 s).
    options.detect_timeout=reconnecting?std::chrono::milliseconds(2500):std::chrono::milliseconds(5000);
    if(hello) {options.agent=*hello;}
    return options;
}
std::shared_ptr<Session> LocalConnection::Opener::openSession(const SessionOptions &options) const {
    // Through drivelink-agent: a typed host name resolves here, off the GUI thread.
    return std::make_shared<Session>(hello?resolveTcpEndpoint(address):address,options);
}
// Discovery can outlast an already-armed owner's watchdog. Keep
// the early status history independently of DeviceModel, which
// installs its observer only after its initial metadata load.
void LocalConnection::Opener::watchArming(Session &session,size_t pending) const {
    auto noteArmed=[weak=std::weak_ptr<Context>(c)](const Frame &frame) {
        if(auto state=weak.lock();state && !state->retired) {
            try {
                const auto event=Client::decodeEvent(frame);
                if(const auto *status=std::get_if<StatusFrame>(&event);status && status->arm_state==1) {state->armedSeen=frame.generation;}
                if(const auto *boot=std::get_if<BootEvent>(&event)) {state->bootReason=boot->reset_reason;}
            // NOLINTNEXTLINE(bugprone-empty-catch): an event that does not decode tells nothing here
            } catch(const Error &) {}
        }
    };
    session.observe(noteArmed);
    Frame early;
    for(size_t i=0;i<pending && !c->retired;++i) {
        if(!session.nextEvent(early,std::chrono::milliseconds(0))) {break;}
        noteArmed(early);
    }
}
// The GUI may use the session from here on; the metadata is still to come.
void LocalConnection::Opener::publish(std::optional<drivelink::agent::HelloAccepted> accepted,int detectedBaud) const {
    post(queue,[self=self,c=c,accepted=std::move(accepted),detectedBaud] {
        if(!self || !self->current(c)) {return;}
        if(detectedBaud>0) {self->m_baud=detectedBaud;self->m_lastBaud=detectedBaud;}
        if(accepted) {
            // An observer first (G6): the holder named by the Hello's
            // device record; Lease events update it from here on.
            const auto &d=accepted->device;
            self->m_agentRecord=d;self->m_agentSince=QDateTime::currentDateTime();
            self->m_lease.reset(accepted->client_id,LeaseHolder{d.holder_id,QString::fromStdString(d.holder_name),d.holder_kind});
            self->pollAgentEvents();self->refreshClients();
        }
        self->m_loadStep=1;
        if(self->m_disarmWhenOpened) {self->disarm();}
        emit self->changed();
    });
}
// The reset reason and uptime feed the reboot notice. Diagnostics
// are optional: their failure does not block the connection.
void LocalConnection::Opener::readDiagnostics(Client &client) const {
    std::optional<DiagInfo> diag;
    // NOLINTNEXTLINE(bugprone-empty-catch): optional, see above
    try {diag=client.diagInfo();} catch(const Error &) {}
    post(queue,[self=self,c=c,diag] {
        if(!self || !self->current(c)) {return;}
        self->m_loadStep=2;self->m_diag=diag;self->m_diagElapsed.start();emit self->changed();
    });
}
void LocalConnection::Opener::loadModel(Client &client) const {
    auto model=std::make_shared<DeviceModel>(client);
    if(c->retired) {return;}
    model->onChange([self=self,weak=std::weak_ptr<Context>(c)](DeviceModel::Change change) {
        if(auto state=weak.lock();self && state && self->current(state)) {
            self->refresh(state,change==DeviceModel::Change::Model);
        }
    });
    {std::lock_guard lock(c->mutex);c->model=std::move(model);}
    post(queue,[self=self,c=c] {
        if(!self || !self->current(c)) {return;}
        if(self->m_opener) {self->m_opener->wait();self->m_opener.reset();}
        self->m_loading=false;self->m_seen.start();self->refresh(c);
    });
}
void LocalConnection::Opener::fail(const Error &error) const {
    post(queue,[self=self,c=c,error] {
        if(!self || !self->current(c)) {return;}
        if(self->m_agent && !self->m_reconnecting) {
            // The Agent tab shows why: unreachable, versions, token, device.
            self->m_agentFailure=gui::agentFailure(error);
        } else if(error.peer_version) {
            self->m_mismatch={{"device",error.peer_version},{"host",protocol::core_wire::kVersion},
                {"endpoint",self->m_endpoint},{"updatable",!self->m_agent && error.peer_version<protocol::core_wire::kVersion &&
                    updatesCore(uint8_t(error.peer_version))}};
        }
        self->report(error);self->finishClose();
    });
}
} // namespace drivelink::gui
