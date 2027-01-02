// The end of a connection: Disconnect, a lost link, and the reconnect that follows a requested
// reboot. finishClose() ends every one of them; the order of its steps is part of its contract.
#include "connection_internal.hpp"
#include <QPointer>

namespace drivelink::gui {
void LocalConnection::disconnectDevice() {
    // Give plant identification time to stop the step and write back its mode.
    if(m_tune.identifying() || m_closing || m_handOver==HandOver::Gone) {return;}
    // Disconnect also ends a lost link's overlay and any reboot follow-up.
    m_reconnecting=false;m_afterLoss=false;clearRebootExpectation();clearLinkTrialState();
    if(!m_context) {
        // Between reconnect attempts after an update's reboot: no link to
        // close, but the update must not wait for one any more.
        otaInterrupted(tr("Disconnected before the device came back."));
        m_linkLost=false;m_previous.reset();m_snapshot.reset();
        m_instances.reset({});m_loops.reset({});m_faults.reset({});
        m_monitor.reset(); // a lost link kept it for the reconnect
        m_command.reset();
        m_tune.reset();
        m_agent.reset();m_lease.clear();m_clients.clear();m_agentHistory.clear();m_historyEntries.clear();
        emit changed();emit disconnected();return;
    }
    m_closing=true;m_closeElapsed.start();
    // A running aux update is aborted first: clearAndClose() waits behind it.
    abortAuxUpdate();
    emit changed();
    // An observer may have explicitly requested DISARM while opening. Await
    // that admitted request; closing must not turn it into a silent cancel.
    if(m_disarmPending) {return;}
    if((!m_agent || m_lease.mine()) && (m_context->owns() || m_setupPending || m_armPending)) {disarm();}
    // Loop statistics are released without a DISARM: they command nothing.
    else if(m_context->ownsAny() || auxJobActive() || m_subsPending || m_livePending || m_monitorPending) {clearAndClose();}
    else {finishClose();}
}
void LocalConnection::retry() {
    if(m_context || m_closing || handingOver() || m_endpoint.isEmpty()) {return;}
    const int baud=m_linkNotReachable?int(kBaudAuto):m_requestedBaud;
    m_linkNotReachable=false;
    m_afterLoss=true;open(m_endpoint,baud,m_lastBaud);
}
void LocalConnection::reconnectAfterReboot() {
    if(!m_reconnecting || m_context || m_closing) {return;}
    const int baud=m_linkExpectation && !m_agent?int(kBaudAuto):m_requestedBaud;
    open(m_endpoint,baud,m_lastBaud);
}
void LocalConnection::clearAndClose() {
    auto c=m_context;auto session=c->getSession();const QPointer<LocalConnection> self(this);
    try {
        session->async<OperationResult>([c,session] {Client client(*session);c->clearAll(client);return OperationResult{};},
            [self,c](auto result) {
                if(!self || !self->current(c)) {return;}
                if(!result) {self->report(result.error());}
                if(!self->m_disarmPending) {self->finishClose();}
            });
    } catch(const Error &e) {report(e);if(!m_disarmPending) {finishClose();}}
}
void LocalConnection::finishClose(bool lost) {
    // A link that goes away while it is given away: whoever gets it finds out.
    const bool leaving=m_handOver==HandOver::Leaving;
    if(leaving) {lost=false;m_handOver=HandOver::Gone;}
    const bool unsentDisarm=m_disarmWhenOpened;
    const bool unconfirmedDisarm=m_disarmPending;
    const bool actionInFlight=!m_actionRunning.isEmpty();
    readClosingReason();
    const auto c=std::move(m_context);
    endSession(c.get());
    resetForClose(lost);
    endRunForClose(lost);
    if(lost && c) {rememberLost(*c);}
    m_linkLost=lost;
    if(!lost) {
        m_snapshot.reset();m_instances.reset({});m_loops.reset({});m_faults.reset({});
        m_edits.clear();m_selected.clear();m_auxSelected.clear();rebuildLayout(true);
    }
    if(c) {followClose(lost);endUpdateForClose();}
    auxInterrupted(m_linkLost || m_reconnecting?tr("The link was lost."):tr("The connection closed."));
    m_otaStatusPending=false;m_auxStatusPending=false;
    if(unsentDisarm) {report(Error(ErrorKind::Cancelled,"DISARM could not be sent before the connection closed"));}
    if(unconfirmedDisarm) {
        Error error(ErrorKind::Connection,"Connection closed before DISARM was confirmed");
        error.family=1;error.op=3;error.has_request_context=true;error.outcome_unknown=true;report(error);
    }
    // Remote mode ends with the connection, except while a reconnect or the
    // link-lost overlay (Retry) still needs the agent and its token.
    if(!m_linkLost && !m_reconnecting) {m_agent.reset();m_lease.clear();m_agentHistory.clear();m_historyEntries.clear();}
    else if(m_agent) {m_lease.clear();}
    // An action in flight may have run; its reply will never arrive.
    if(actionInFlight && c) {emit notification(tr("The connection closed while an action was running; it may have run. It was not retried."),2);}
    emit changed();emit liveChanged();if(c) {emit disconnected();}
    if(leaving) {linkIsFree();}
}
// The agent's Closing event usually precedes the link's end by moments:
// read its reason for the link-lost overlay before the session goes.
void LocalConnection::readClosingReason() {
    if(!m_agent || !m_context) {return;}
    const auto s=m_context->getSession();
    if(!s) {return;}
    Frame f;
    while(s->nextAgentEvent(f)) {
        const auto event=drivelink::agent::decodeEvent(f.payload);
        if(!event || event->event!=uint8_t(protocol::defs::AgentEvent::Closing)) {continue;}
        const auto reason=drivelink::agent::decodeClosing(event->body);
        m_agentClosing=reason && *reason==uint8_t(protocol::defs::AgentCloseReason::Shutdown)
            ?tr("The agent is shutting down"):tr("The agent lost the device");
    }
}
void LocalConnection::endSession(Context *c) {
    if(c) {
        c->retired=true;++c->safety;c->stopKeepers();
        if(auto s=c->getSession()) {s->close();}
    }
    if(m_opener) {m_opener->wait();m_opener.reset();}
    // close() has joined I/O and completed admitted requests; joining the
    // opener prevents further startup posts. Drain callback chains too. An
    // active callback can itself close, so exclude its delivery stack.
    while(m_dispatch->pending>m_dispatch->running) {
        QCoreApplication::sendPostedEvents(m_dispatch->receiver,QEvent::MetaCall);
        std::this_thread::yield();
    }
}
void LocalConnection::resetForClose(bool lost) {
    dropLiveEdit();m_leasePending=false;m_clientsPending=false;m_clients.clear();
    m_loading=false;m_closing=false;m_groupsReady=false;m_setupPending=false;m_arming=false;m_armReplied=false;m_ownArm=false;
    m_armPending=false;m_disarmPending=false;m_disarmAgain=false;m_ackPending=false;m_waitingDisarm=false;
    m_disarmWhenOpened=false;m_subsPending=false;m_configAction.clear();m_loadStep=0;
    m_linkConfirmBusy=false;m_linkSettlePending=false;
    resetLive();m_livePending=false;m_actionRunning.clear();m_actionResults.clear();
    // A lost link keeps Monitor's plot set, as Layout keeps its selection.
    resetMonitorGroups();m_monitorPending=false;
    if(lost) {m_monitor.lose();} else {m_monitor.reset();}
    // A lost link keeps the card's inputs for the same device, like Monitor.
    if(lost) {m_command.clearGroups();} else {m_command.reset();}
    m_command.setBlocked(tr("Not connected"));
}
void LocalConnection::endRunForClose(bool lost) {
    const auto modeBack=unrestoredMode();
    if(m_tuneRun) {endTuneRun(lost?tr("The link was lost during the run; nothing was recorded"):QString(),TuneEnd::DeviceGone);}
    m_tuneRelease.reset();m_tuneTimer.stop();
    if(!modeBack.isEmpty()) {
        dropModeRestore();
        emit notification(lost?tr("The link was lost before plant identification wrote back %1: check the mode after reconnecting (unsaved)").arg(modeBack)
                               :tr("Disconnected before plant identification wrote back %1: check the mode when you connect again (unsaved)").arg(modeBack),2);
    }
    m_tuneRefresh.stop();
    // Runs stay for the same device (H2e-2 saves them); the rest goes.
    m_tune.reset();
}
// A close during plant identification may leave its mode set (unsaved).
// The value it should have gone back to, e.g. "mode: velocity"; empty when it did.
QString LocalConnection::unrestoredMode() const {
    if(m_modeRestore) {return m_modeRestore->text;}
    // A queued write-back that is gone has ended (written back, or refused with its own toast).
    if(!m_tuneRun || !m_tuneRun->identify || !m_tuneRun->modeWritten || m_tuneRun->restoreQueued || !m_snapshot) {return {};}
    const auto &id=*m_tuneRun->identify;
    if(!id.mode || !id.previous) {return {};}
    QString modeBack=id.mode->label;
    for(const auto &choice:modeChoices(*m_snapshot,id.run.controller.key)) {
        if(choice.item==id.mode->item && choice.value==*id.previous) {modeBack=choice.label;}
    }
    return modeBack;
}
// Remember the device for the reboot notice after a reconnect.
void LocalConnection::rememberLost(Context &c) {
    std::optional<uint64_t> uptime;
    if(m_diag && m_diagElapsed.isValid()) {uptime=m_diag->uptime_us+uint64_t(m_diagElapsed.elapsed())*1000;}
    m_previous=Previous{deviceId(),deviceName(),unsaved(),uptime};m_lossElapsed.start();
    if(c.savedBeforeReboot) {m_savedBeforeReboot=true;forgetChanges(deviceId());}
    // A link that stalled could not release this GUI's statistics groups.
    std::lock_guard lock(c.mutex);
    m_staleSubs.clear();m_staleId=deviceId();
    for(const auto &o:c.subs) {m_staleSubs.push_back({o.id,o.loop,o.epoch,o.refs});}
}
// Whether a reconnect follows the end of a connection.
void LocalConnection::followClose(bool lost) {
    if(m_reconnecting && !m_agent && !m_mismatch.isEmpty()) {
        // The device came back with another core version: no retry can help,
        // and the Connect page shows both versions.
        m_reconnecting=false;clearRebootExpectation();m_linkExpectation.reset();
        otaInterrupted(tr("The device came back with another core protocol version."));
    } else if(m_reconnecting) {
        // A reconnect attempt after a requested reboot failed: retry within
        // the window. Only the link is reopened; REBOOT is never repeated.
        const int window=rebootWindowMs();
        const qint64 elapsed=m_linkExpectation && m_linkWaitElapsed.isValid()?m_linkWaitElapsed.elapsed():m_reconnectElapsed.elapsed();
        if(elapsed<window) {QTimer::singleShot(500,this,[this] {reconnectAfterReboot();});}
        else {giveUpReconnect();}
    } else if(lost && m_expectReboot) {
        m_reconnecting=true;m_linkLost=false;m_reconnectElapsed.start();
        if(m_ota && m_ota->phase==OtaJob::Phase::Rebooting) {m_ota->phase=OtaJob::Phase::Reconnecting;}
        QTimer::singleShot(300,this,[this] {reconnectAfterReboot();});
    } else if(!lost && m_afterLoss) {
        // Retry failed: keep the link-lost overlay with its error.
        m_afterLoss=false;m_linkLost=true;
    }
}
int LocalConnection::rebootWindowMs() const {
    if(m_linkExpectation) {return m_linkWaitOverrideMs>0?m_linkWaitOverrideMs:m_linkWaitMs;}
    if(!m_ota || !m_ota->active()) {return m_reconnectWindowMs;}
    return m_reconnectWindowMs+int(otaInstallAllowance(m_ota->candidate.platform).count());
}
void LocalConnection::giveUpReconnect() {
    const bool wasLink=m_linkExpectation.has_value();
    if(wasLink) {
        m_linkNotReachable=true;
        m_linkNotReachableOld=formatLink(m_linkExpectation->confirmed);
        m_linkNotReachableNew=formatLink(m_linkExpectation->trial);
        m_linkNotReachablePins=!m_linkExpectation->trial.sameWiring(m_linkExpectation->confirmed);
        m_linkNotReachableTransport=transportChange(m_linkExpectation->trial,m_linkExpectation->confirmed);
        m_linkExpectation.reset();
    }
    m_reconnecting=false;clearRebootExpectation();m_linkLost=true;
    otaInterrupted(tr("The device did not reconnect after its reboot."));
    report(Error(ErrorKind::Connection,wasLink?linkOutcomeText(LinkOutcome::NotReachable):"The device did not reconnect after its reboot"));
}
// endSession() drained an update's completions without a current context.
void LocalConnection::endUpdateForClose() {
    if(m_reconnecting) {return;}
    otaInterrupted(m_linkLost && !m_expectReboot?tr("The link was lost."):tr("The connection closed."));
}
} // namespace drivelink::gui
