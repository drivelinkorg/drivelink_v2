// The link of this window for an installation of the Firmware page (distribution/D-DU9a-3). host/update opens the device
// itself, because it has to follow it through restarts and across versions, and a port has room for one. So this
// connection closes first and connects again afterwards. Meanwhile the window can't DISARM: nothing is armed, and the
// device refuses ARM while it is updated.
#include "connection_internal.hpp"
#include "hand_over.hpp"
#include <drivelink/update/updater.hpp>
#include <QPointer>

namespace drivelink::gui {
UpdateFailure updateFailure(const std::exception_ptr &error) {
    try {std::rethrow_exception(error);}
    catch(const update::UpdateError &e) {
        return {QString::fromUtf8(e.what()),QString::fromStdString(update::nextStep(e.code)),e.code,update::listIsOld(e)};
    }
    catch(const Error &e) {return {errorText(e),{},{},false};}
    catch(const std::exception &e) {return {QString::fromUtf8(e.what()),{},{},false};}
}
DeviceRead readForUpdate(Client &client) {
    try {return {update::readDevice(client),{}};}
    catch(const std::exception &) {return {{},updateFailure(std::current_exception())};}
}

// The refused device of an older version, which has no connection: only host/update can talk to it.
bool LocalConnection::olderDevice() const {
    return !m_context && !m_closing && m_mismatch.value("updatable").toBool();
}
QString LocalConnection::handOverBlocked() const {
    if(olderDevice() && m_handOver==HandOver::None) {return {};}
    // host/update installs only on a disarmed device, and a fault isn't that.
    if(ready() && armState()==2) {return tr("A fault is latched: acknowledge it first");}
    return updateBlocked();
}
bool LocalConnection::prepareHandOver() {
    if(m_handOver!=HandOver::None || !handOverBlocked().isEmpty()) {return false;}
    m_handOver=HandOver::Preparing;
    emit changed();
    return true;
}
bool LocalConnection::handOver() {
    if(m_handOver!=HandOver::Preparing) {return false;}
    // Asked again: a download can take minutes.
    m_handOver=HandOver::None;
    if(!handOverBlocked().isEmpty()) {emit changed();return false;}
    m_handOverAgent=m_agent;
    if(olderDevice()) {m_handOver=HandOver::Gone;linkIsFree();return true;}
    m_candidates.remove(deviceId()); // an image of before says nothing about the build that comes
    m_handOver=HandOver::Leaving;
    disconnectDevice(); // finishClose() goes on
    return true;
}
// Later, so that whoever closed the connection has finished.
void LocalConnection::linkIsFree() {
    QMetaObject::invokeMethod(this,[this] {if(m_handOver==HandOver::Gone) {emit handedOver();}},Qt::QueuedConnection);
    emit changed();
}
update::Link LocalConnection::handOverLink() const {
    update::Link link{m_endpoint.toStdString(),{}};
    // The update can change the rate, as when the saved settings are lost with it.
    link.options.baud=kBaudAuto;
    link.options.last_baud=unsigned(std::max(0,m_baud>0?m_baud:m_lastBaud));
    if(m_handOverAgent) {
        link.options.agent=AgentHello{m_handOverAgent->token.toStdString(),m_handOverAgent->device.toStdString(),
                                      m_clientName.toStdString(),uint8_t(protocol::defs::AgentClientKind::Gui)};
    }
    return link;
}
void LocalConnection::takeBack(bool connect) {
    const bool gone=m_handOver==HandOver::Gone;
    if(m_handOver==HandOver::None) {return;}
    m_handOver=HandOver::None;
    const auto agent=std::exchange(m_handOverAgent,{});
    if(!gone || !connect) {emit changed();return;}
    // As after a reboot: a device whose update failed can still be starting.
    clearRebootExpectation();clearLinkTrialState();
    m_previous.reset();m_notice.clear();m_staleSubs.clear();m_afterLoss=false;
    m_agent=agent;m_requestedBaud=int(kBaudAuto);
    m_reconnecting=true;m_reconnectElapsed.start();
    reconnectAfterReboot();
}
bool LocalConnection::readForUpdate(std::function<void(DeviceRead)> done) {
    auto c=m_context;const auto session=c?c->getSession():nullptr;
    // The service executor runs one job at a time, so this never meets a group mutation of this window.
    if(!ready() || !session || armState()!=0 || m_arming || m_handOver!=HandOver::None) {return false;}
    const QPointer<LocalConnection> self(this);
    try {
        Client(*session).async([](Client &client) {return gui::readForUpdate(client);},
            [self,c,done=std::move(done)](std::expected<DeviceRead,Error> result) {
                if(!self) {return;}
                if(!self->current(c)) {result=std::unexpected(Error(ErrorKind::Cancelled,"The connection closed"));}
                done(result?std::move(*result):DeviceRead{{},updateFailure(std::make_exception_ptr(result.error()))});
            });
        return true;
    } catch(const Error &) {return false;} // no room for another request
}
} // namespace drivelink::gui
