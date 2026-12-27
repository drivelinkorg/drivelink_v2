#pragma once
// Shared by the LocalConnection sources (connection.cpp, connection_ota.cpp);
// not part of the backend's interface.
#include "connection.hpp"
#include <drivelink/buffers.hpp>
#include <drivelink/command.hpp>
#include <drivelink/protocol/gen/registry.hpp>
#include <QCoreApplication>
#include <QFileInfo>
#include <expected>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

namespace drivelink::gui {
struct GuiDispatch {
    QObject *receiver=new QObject(qApp);
    std::atomic<size_t> pending{0};
    size_t running=0; // GUI thread only, including nested close-time delivery.
};
namespace detail {
// Each queued functor retains its target until consumed, including after close.
// Session bounds outstanding requests and event deliveries before this queue.
// Safe from libdrivelink's std::thread executors (callbacks and OTA progress on
// services): Qt::QueuedConnection reads only receiver's QThreadData and never
// adopts the calling thread (QThreadData::current(true)), avoiding Windows MinGW
// QAdoptedThread FLS teardown crashes. Keep non-QThread callables free of
// QObject construction and other thread-adopting Qt APIs.
inline void post(const std::shared_ptr<GuiDispatch> &queue,Task task) {
    ++queue->pending;
    QMetaObject::invokeMethod(queue->receiver,[queue,task=std::move(task)]() mutable {
        struct Delivery {
            std::shared_ptr<GuiDispatch> queue;
            ~Delivery() {--queue->running;--queue->pending;}
        } delivery{queue};
        ++queue->running;task();
    },Qt::QueuedConnection);
}
// An update's progress callback: whether to go on. Tests and screenshots hold
// it once `percent` reaches `pause` (-1: never), until it is released or stopped.
template<class Stopped> bool updateGoesOn(const std::atomic<int> &pause,int percent,Stopped stopped) {
    while(pause.load()>=0 && percent>=pause.load() && !stopped()) {std::this_thread::sleep_for(std::chrono::milliseconds(20));}
    return !stopped();
}
struct Owned {
    CommandPlan plan;uint8_t epoch;uint64_t generation;
    std::shared_ptr<CommandGroup> keeper;
};
inline bool matches(const Owned &o,const Group &g) {
    return g.kind==GroupKind::Command && g.id==o.plan.id && g.configured &&
        g.loop==o.plan.loop && g.epoch==o.epoch && g.refs==o.plan.refs;
}
// A GUI-owned subscription: one loop's statistic signals, (live) the
// Layout selection's signals, or (monitor) one plotted loop of Monitor.
struct OwnedSub {
    uint8_t id,loop,epoch;uint64_t generation;std::vector<Ref> refs;
    std::shared_ptr<GroupBuffer> buffer;
    bool live=false;
    bool monitor=false;
    uint16_t divider=1;
    bool statistics() const {return !live && !monitor;}
};
inline bool matches(const OwnedSub &o,const Group &g) {
    return g.kind==GroupKind::Subscription && g.id==o.id && g.configured &&
        g.loop==o.loop && g.epoch==o.epoch && g.refs==o.refs;
}
// The LIST shows exactly what this record configured: the only case in which
// a slot is cleared or reused as ours.
template<class Record> bool listed(const GroupList &list,const Record &o) {
    return std::any_of(list.groups.begin(),list.groups.end(),[&](const Group &g){return matches(o,g);});
}
// The same subscription record: kind, boot, slot, epoch and refs.
inline bool sameSub(const OwnedSub &a,const OwnedSub &b) {
    return a.live==b.live && a.monitor==b.monitor && a.generation==b.generation && a.id==b.id &&
        a.epoch==b.epoch && a.refs==b.refs;
}
// A subscription slot in a LIST, configured or free (end() when there is none).
inline std::vector<Group>::const_iterator subSlot(const GroupList &list,uint8_t id) {
    return std::find_if(list.groups.begin(),list.groups.end(),[&](const Group &g){return g.kind==GroupKind::Subscription && g.id==id;});
}
// Busy/Withdrawn: the loop missed its claim window, so the group mutation
// changed nothing.
inline bool withdrawn(const Error &e) {
    return e.kind==ErrorKind::Rejected && e.result==uint8_t(protocol::defs::Result::Busy) &&
        e.detail==uint8_t(protocol::defs::Detail::Withdrawn);
}
// Runs a group mutation, sending it at most twice more while it is
// Busy/Withdrawn (it changed nothing, so this is not a blind repeat) and the
// connection has not retired; any other error is the caller's.
template<class C,class F> auto withRetry(const C &c,F &&f) {
    for(int attempt=1;;++attempt) {
        try {return f();}
        catch(const Error &e) {if(!withdrawn(e) || attempt>=3 || c->retired) {throw;}}
    }
}
inline QString formatLink(const LinkSettings &l) {
    if(!l.uart()) {return QCoreApplication::translate("LocalConnection","USB CDC");}
    return QStringLiteral("%1 baud · TX %2 / RX %3").arg(l.baud).arg(l.tx_pin).arg(l.rx_pin);
}
// A change of transport moves the host: the trial is confirmed from the new one.
inline bool transportChange(const LinkSettings &a,const LinkSettings &b) {return a.transport!=b.transport;}
} // namespace detail
using namespace detail;
struct LocalConnection::Context {
    std::mutex mutex;
    std::shared_ptr<Session> session;
    std::shared_ptr<DeviceModel> model;
    std::vector<Owned> owned;
    std::vector<OwnedSub> subs;
    std::atomic<bool> retired{false};
    std::atomic<int> bootReason{-1};
    // Set by the service executor once SAVE of Save and reboot succeeded,
    // so a link drop before the reply callback still knows it.
    std::atomic<bool> savedBeforeReboot{false};
    std::atomic<uint64_t> safety{0};
    std::atomic<uint64_t> armedSeen{0};
    // Remote mode: bumps whenever this window gains or loses the lease, so
    // a command setup or ARM started under another lease is recognised.
    std::atomic<uint64_t> leaseEpoch{0};
    std::shared_ptr<Session> getSession() {std::lock_guard lock(mutex);return session;}
    std::shared_ptr<DeviceModel> getModel() {std::lock_guard lock(mutex);return model;}
    bool owns() {std::lock_guard lock(mutex);return !owned.empty();}
    bool ownsAny() {std::lock_guard lock(mutex);return !owned.empty() || !subs.empty();}
    // SUB_CONFIG landed on a newer boot than its setup was for, so nothing
    // tracks the slot: clear it on an exact LIST match, or record it under
    // that boot so the next setup or close reconciles it.
    void releaseStray(Client &client,const OwnedSub &o) {
        try {
            if(listed(client.groups(),o)) {client.groupClear(o.id,false);}
            return;
        // NOLINTNEXTLINE(bugprone-empty-catch): kept below for the next setup or close
        } catch(const Error &) {}
        std::lock_guard lock(mutex);subs.push_back(o);
    }
    // The records of one kind (`&OwnedSub::live` or `&OwnedSub::monitor`) on
    // this boot.
    std::vector<OwnedSub> subsOf(bool OwnedSub::*kind,uint64_t generation) {
        std::lock_guard lock(mutex);std::vector<OwnedSub> result;
        for(const auto &o:subs) {if(o.*kind && o.generation==generation) {result.push_back(o);}}
        return result;
    }
    void forgetSub(const OwnedSub &o) {std::lock_guard lock(mutex);std::erase_if(subs,[&](const OwnedSub &s){return sameSub(s,o);});}
    // The records of one kind that `list` confirms. A record the device no
    // longer holds exactly is not ours any more and is forgotten.
    std::vector<OwnedSub> confirmedSubs(bool OwnedSub::*kind,uint64_t generation,const GroupList &list) {
        std::vector<OwnedSub> result;
        for(const auto &o:subsOf(kind,generation)) {
            if(listed(list,o)) {result.push_back(o);} else {forgetSub(o);}
        }
        return result;
    }
    // The subscription-slot lifecycle of the live group and Monitor's
    // groups (connection_live.cpp, connection_monitor.cpp), on the serial
    // service executor, one mutation at a time:
    // - `intent` (a free slot, or one of ours LIST confirmed, at the slot's
    //   epoch + 1) is recorded before SUB_CONFIG, so close reconciles an
    //   unanswered mutation;
    // - Busy/Withdrawn is sent again at most twice (it changed nothing); a
    //   refusal changed nothing either, so its record is forgotten, while an
    //   uncertain outcome keeps it;
    // - a SUB_CONFIG that lands on a newer boot releases its slot on an exact
    //   LIST match, or records it under that boot (releaseStray);
    // - a successful configure drops every other record for that slot on this
    //   boot, of any kind (a stale unanswered intent included): none can match
    //   it any more.
    // `setup` and `owner` name the caller in the errors ("live", "Live").
    std::shared_ptr<GroupBuffer> configureSub(Session &link,Client &client,const OwnedSub &intent,uint16_t divider,
                                              size_t depth,const std::string &setup,const std::string &owner) {
        {std::lock_guard lock(mutex);subs.push_back(intent);}
        GroupMutation configured;
        try {configured=withRetry(this,[&]{return client.subConfigure(intent.id,intent.loop,divider,intent.refs);});}
        catch(const Error &e) {
            // A refusal changed nothing: the slot keeps what it held.
            if(!e.outcome_unknown) {forgetSub(intent);}
            throw;
        }
        if(configured.generation!=intent.generation) {
            auto stray=intent;stray.epoch=configured.epoch;stray.generation=configured.generation;
            releaseStray(client,stray);
            throw Error(ErrorKind::Cancelled,"Device rebooted during "+setup+" setup");
        }
        auto buffer=link.subscribeBuffer(intent.id,configured.epoch,intent.refs.size(),depth,configured.generation);
        std::lock_guard lock(mutex);
        if(retired) {throw Error(ErrorKind::Cancelled,owner+" ownership was invalidated");}
        const auto record=std::find_if(subs.begin(),subs.end(),[&](const OwnedSub &s){return sameSub(s,intent);});
        if(record==subs.end()) {throw Error(ErrorKind::Cancelled,owner+" ownership was invalidated");}
        record->epoch=configured.epoch;record->buffer=buffer;
        std::erase_if(subs,[&](const OwnedSub &s) {
            return s.id==intent.id && s.generation==intent.generation &&
                !(s.live==intent.live && s.monitor==intent.monitor && s.epoch==configured.epoch && s.refs==intent.refs && s.buffer);
        });
        return buffer;
    }
    void stopKeepers() {std::lock_guard lock(mutex);for(auto &o:owned) {if(o.keeper) {o.keeper->stop();}}}
    // Remote mode, the lease ended: the agent cleared this window's command
    // groups, but a CMD_CONFIG in flight may still land under a lease held
    // again by then. The records wait for the next setup, which clears an
    // exact match first (clearReleased). Guarded by mutex.
    std::vector<Owned> released;
    void releaseOwned() {
        stopKeepers();
        std::lock_guard lock(mutex);
        for(auto &o:owned) {o.keeper.reset();released.push_back(std::move(o));}
        owned.clear();
    }
    // Called only on the serial service executor, while this window holds
    // the lease and the device is disarmed (command setup). One attempt; a
    // failed LIST or CLEAR never stops the setup (a leftover group of ours
    // has no keeper, so at worst ARM is refused or the watchdog disarms).
    void clearReleased(Client &client) {
        std::vector<Owned> copy;
        {std::lock_guard lock(mutex);copy.swap(released);}
        if(copy.empty()) {return;}
        try {
            const auto list=client.groups();
            for(const auto &o:copy) {
                if(client.session().generation()==o.generation && listed(list,o)) {
                    // NOLINTNEXTLINE(bugprone-empty-catch): one attempt, see above
                    try {client.groupClear(o.plan.id,true);} catch(const Error &) {}
                }
            }
        // NOLINTNEXTLINE(bugprone-empty-catch): one attempt, see above
        } catch(const Error &) {}
    }
    // Called only on the serial service executor. Never clears a slot without
    // matching its generation, epoch and complete configuration after a read.
    void clearOwned(Client &client) {
        std::vector<Owned> copy;
        {std::lock_guard lock(mutex);copy=owned;}
        stopKeepers();
        for(const auto &o:copy) {
            // One LIST per record: each clear changes what the next one reads.
            if(client.session().generation()==o.generation && listed(client.groups(),o)) {client.groupClear(o.plan.id,true);}
        }
        std::lock_guard lock(mutex);owned.clear();
    }
    // Close-time cleanup of everything this connection configured. The
    // statistics groups are released even when a command clear failed.
    void clearAll(Client &client) {
        std::optional<Error> failure;
        try {clearOwned(client);} catch(const Error &e) {failure=e;}
        clearSubs(client);
        if(failure) {throw *failure;}
    }
    // Same rule for loop-statistics subscriptions: clear only an exact match.
    void clearSubs(Client &client) {
        std::vector<OwnedSub> copy;
        {std::lock_guard lock(mutex);copy=subs;}
        if(copy.empty()) {return;}
        const auto list=client.groups();
        for(const auto &o:copy) {
            if(client.session().generation()==o.generation && listed(list,o)) {client.groupClear(o.id,false);}
        }
        std::lock_guard lock(mutex);subs.clear();
    }
};

template<class Image> QVariantMap LocalConnection::readImage(const QString &fileOrUrl,Image (*load)(const std::string &),
    std::function<QString()> blocked,std::function<QVariantMap(std::shared_ptr<const Image>,const QString &path)> accept,
    void (Connection::*finished)(QVariantMap)) {
    using Read=std::expected<std::shared_ptr<const Image>,QString>;
    cancelInspection();
    const auto path=chosenPath(fileOrUrl);
    const auto fileName=path.isEmpty()?fileOrUrl:QFileInfo(path).fileName();
    const auto refused=[path,fileName](const QString &problem) -> QVariantMap {
        return {{"ok",false},{"problem",problem},{"fileName",fileName},{"path",path}};
    };
    if(path.isEmpty()) {return refused(tr("Only local files can be read"));}
    if(const auto why=m_imageFiles.blocked(path);!why.isEmpty()) {return refused(tr("Cannot read this file: %1").arg(why));}
    const auto inspection=m_inspection;const auto serial=m_connectionSerial;
    const auto generation=m_snapshot?m_snapshot->generation:0;
    m_inspectionPath=path;
    m_imageFiles.start(FileJobs::Read,path,[path,load](const picker::Stopped &) -> Read {
        try {return std::make_shared<const Image>(load(path.toUtf8().toStdString()));}
        catch(const Error &e) {return std::unexpected(errorText(e));}
        catch(const std::exception &e) {return std::unexpected(QString::fromUtf8(e.what()));}
    },[this,refused,path,inspection,serial,generation,blocked=std::move(blocked),accept=std::move(accept),finished](Read image) {
        if(m_inspection!=inspection) {return;} // cancelled, or another image was chosen
        m_inspectionPath.clear();
        const auto dropped=[&refused](const QString &why) {return refused(tr("%1. The image was not kept; choose it again.").arg(why));};
        const bool sameDevice=m_connectionSerial==serial && (m_snapshot?m_snapshot->generation:0)==generation;
        if(!image) {emit (this->*finished)(refused(image.error()));return;}
        if(!sameDevice) {emit (this->*finished)(dropped(tr("The device reconnected or rebooted while the image was read")));return;}
        if(const auto why=blocked();!why.isEmpty()) {emit (this->*finished)(dropped(why));return;}
        emit (this->*finished)(accept(std::move(*image),path));
    });
    return {{"reading",true},{"ok",false},{"fileName",fileName},{"path",path}};
}
} // namespace drivelink::gui
