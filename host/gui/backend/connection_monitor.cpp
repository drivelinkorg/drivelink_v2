// Monitor's subscription groups on LocalConnection: one per plotted loop.
//
// They follow the loop-statistics and live-group rules: free slots only,
// after command setup, the statistics groups and the live group;
// intent is recorded before SUB_CONFIG so close reconciles an unanswered
// mutation; a slot is reused or cleared only when LIST shows it still holds
// exactly what this GUI configured; Busy/Withdrawn is retried twice (it
// guarantees no change); a SUB_CONFIG that lands on a newer boot releases
// its slot. One group mutation at a time across live and Monitor; when one
// completes, the latest plot set is applied. Every pass ends with a LIST
// read, which the link budget and the free-slot count use.
#include "connection_internal.hpp"
#include <drivelink/protocol/gen/registry.hpp>
#include <drivelink/protocol/gen/type_system.hpp>
#include <QPointer>
#include <set>

namespace drivelink::gui {
namespace {
namespace defs=protocol::defs;
constexpr int kMonitorRetries=3;
QString signature(uint64_t generation,const std::vector<MonitorPlan> &plans) {
    QString text=QString::number(generation);
    for(const auto &p:plans) {
        text+=QString("|%1/%2").arg(p.loop).arg(p.divider);
        for(const auto &r:p.refs) {text+=QString(":%1.%2.%3").arg(r.type).arg(r.instance).arg(r.item);}
    }
    return text;
}
}

// What a pass left on the device, and why a loop has no plots.
struct LocalConnection::MonitorSetup {
    // One plotted loop's group on the device.
    struct Slot {
        MonitorPlan plan;
        uint8_t id=0;
        std::shared_ptr<GroupBuffer> buffer;
    };
    std::vector<Slot> groups;
    GroupList list;
    std::string note;
    std::optional<Error> error;

    void refused(const Error &e) {note.clear();error=e;}
};
// A pass of the setup, on the service executor.
struct LocalConnection::MonitorPass {
    std::shared_ptr<Context> c;
    std::shared_ptr<Session> session;
    uint64_t generation=0;
    std::vector<MonitorPlan> want;

    MonitorSetup run() const;
private:
    // The groups this pass works on: ours per plotted loop, and every slot that is spoken for.
    struct Slots { std::vector<std::optional<OwnedSub>> assigned; std::set<uint8_t> taken; };
    void checkConnection() const {
        if(c->retired || session->generation()!=generation) {throw Error(ErrorKind::Cancelled,"Connection changed during Monitor setup");}
    }
    [[nodiscard]] Slots assign(const std::vector<OwnedSub> &mine) const;
    bool clearUnplotted(Client &client,const std::vector<OwnedSub> &mine,const Slots &use,MonitorSetup &result) const;
    void setUp(Client &client,const GroupList &groups,const MonitorPlan &plan,const std::optional<OwnedSub> &owned,
               std::set<uint8_t> &taken,MonitorSetup &result) const;
};
LocalConnection::MonitorSetup LocalConnection::MonitorPass::run() const {
    checkConnection();
    Client client(*session);
    MonitorSetup result;
    auto groups=client.groups();
    // Our records that LIST confirms.
    const auto mine=c->confirmedSubs(&OwnedSub::monitor,generation,groups);
    auto use=assign(mine);
    if(clearUnplotted(client,mine,use,result)) {groups=client.groups();}
    for(size_t i=0;i<want.size();++i) {
        checkConnection();
        setUp(client,groups,want[i],use.assigned[i],use.taken,result);
    }
    result.list=client.groups();
    return result;
}
// Each plotted loop keeps its slot.
LocalConnection::MonitorPass::Slots LocalConnection::MonitorPass::assign(const std::vector<OwnedSub> &mine) const {
    Slots use;use.assigned.resize(want.size());
    for(size_t i=0;i<want.size();++i) {
        const auto it=std::find_if(mine.begin(),mine.end(),[&](const OwnedSub &o){return o.loop==want[i].loop && !use.taken.contains(o.id);});
        if(it!=mine.end()) {use.assigned[i]=*it;use.taken.insert(it->id);}
    }
    return use;
}
// Slots of loops no longer plotted are cleared first, so they are free again. Whether one was.
bool LocalConnection::MonitorPass::clearUnplotted(Client &client,const std::vector<OwnedSub> &mine,const Slots &use,MonitorSetup &result) const {
    bool cleared=false;
    for(const auto &o:mine) {
        if(use.taken.contains(o.id)) {continue;}
        try {withRetry(c,[&]{return client.groupClear(o.id,false);});c->forgetSub(o);cleared=true;}
        catch(const Error &e) {
            // Anything but a definite refusal keeps the record so close reconciles it.
            if(e.kind==ErrorKind::Cancelled || e.kind==ErrorKind::Connection) {throw;}
            result.refused(e);
        }
    }
    return cleared;
}
// One loop's group: kept, reconfigured on its own slot, or on a free one.
void LocalConnection::MonitorPass::setUp(Client &client,const GroupList &groups,const MonitorPlan &plan,const std::optional<OwnedSub> &owned,
                                         std::set<uint8_t> &taken,MonitorSetup &result) const {
    // Unchanged: keep streaming into the same buffer.
    if(owned && owned->buffer && owned->refs==plan.refs && owned->divider==plan.divider &&
       subSlot(groups,owned->id)!=groups.groups.end() && subSlot(groups,owned->id)->divider==plan.divider) {
        result.groups.push_back({plan,owned->id,owned->buffer});return;
    }
    uint8_t id=0;
    if(owned) {id=owned->id;}
    else {
        // Only free slots: another client's subscriptions are never reused.
        const auto free=std::find_if(groups.groups.begin(),groups.groups.end(),[&](const Group &g) {
            return g.kind==GroupKind::Subscription && !g.configured && !taken.contains(g.id);
        });
        if(free==groups.groups.end()) {result.error.reset();result.note="No free subscription slot";return;}
        id=free->id;
    }
    taken.insert(id);
    const OwnedSub intent{id,plan.loop,uint8_t(subSlot(groups,id)->epoch+1),generation,plan.refs,{},false,true,plan.divider};
    try {
        auto buffer=c->configureSub(*session,client,intent,plan.divider,2048,"Monitor","Monitor");
        result.groups.push_back({plan,id,std::move(buffer)});
    } catch(const Error &e) {
        // One loop's refusal leaves only that loop without plots.
        if(e.kind==ErrorKind::Cancelled || e.kind==ErrorKind::Connection) {throw;}
        result.refused(e);
    }
}

void LocalConnection::setPage(const QString &page) {
    if(page==m_page) {return;}
    m_page=page;
    // A slider still pressed when Monitor is left counts as released
    // (dead-man); latched values keep running (user decision 2026-11-18).
    m_command.releaseHeld();
    // The live group follows the page; Monitor re-reads the slots.
    if(page==QLatin1String("monitor")) {m_monitorListStale=true;}
    if(page==QLatin1String("auxControllers")) {readAuxStatus();}
    syncLive();syncMonitor();
}

void LocalConnection::resetMonitorGroups() {
    m_monitorGroups.clear();m_monitorAttempt.clear();m_monitorListStale=true;m_monitorRetries=0;
}

void LocalConnection::syncMonitor() {
    auto c=m_context;
    if(!subsMutable()) {return;}
    const auto generation=m_snapshot->generation;
    const auto want=m_monitor.plans();
    const auto attempt=signature(generation,want);
    const bool list=m_monitorListStale && m_page==QLatin1String("monitor");
    if(attempt==m_monitorAttempt && !list) {return;}
    if(want.empty() && m_monitorGroups.empty() && c->subsOf(&OwnedSub::monitor,generation).empty() && !list) {
        m_monitorAttempt=attempt;m_monitor.setNote({});return;
    }
    auto session=c->getSession();if(!session) {return;}
    m_monitorAttempt=attempt;m_monitorListStale=false;m_monitorPending=true;
    const QPointer<LocalConnection> self(this);
    try {
        session->async<MonitorSetup>([pass=MonitorPass{c,session,generation,want}] {return pass.run();},
                                     [self,c,generation](std::expected<MonitorSetup,Error> result) {
            if(!self || !self->current(c)) {return;}
            self->m_monitorPending=false;
            if(!self->m_snapshot || self->m_snapshot->generation!=generation) {
                self->resetMonitorGroups();self->syncLive();self->syncMonitor();return;
            }
            if(!result) {self->monitorSetupFailed(c,result.error());} else {self->applyMonitorSetup(*result);}
            self->syncLive();self->syncMonitor();
        });
    } catch(const Error &e) {m_monitorPending=false;m_monitor.setNote(errorText(e));}
}
// Plotting stops. The same plot set is tried again a few times
// (a timed-out read or a busy device); after that, the next
// change of the plot set or a return to the page tries again.
void LocalConnection::monitorSetupFailed(const std::shared_ptr<Context> &c,const Error &error) {
    m_monitorGroups.clear();
    m_monitor.setNote(tr("Plotting stopped: %1").arg(errorText(error)));
    if(m_monitorRetries>=kMonitorRetries) {return;}
    ++m_monitorRetries;
    const QPointer<LocalConnection> self(this);
    QTimer::singleShot(2000,this,[self,c] {
        if(!self || !self->current(c)) {return;}
        self->m_monitorAttempt.clear();self->syncMonitor();
    });
}
void LocalConnection::applyMonitorSetup(const MonitorSetup &setup) {
    std::vector<MonitorGroup> next;
    for(const auto &g:setup.groups) {
        MonitorGroup group{g.plan,m_snapshot->generation,g.id,g.buffer,std::nullopt};
        // A kept group keeps its counter: no loss is counted across a pass.
        const auto old=std::find_if(m_monitorGroups.begin(),m_monitorGroups.end(),[&](const MonitorGroup &m){return m.buffer==g.buffer;});
        if(old!=m_monitorGroups.end()) {group.counter=old->counter;}
        next.push_back(std::move(group));
    }
    m_monitorGroups=std::move(next);
    m_monitor.setNote(setup.error?errorText(*setup.error):QString::fromStdString(setup.note));
    m_monitorRetries=0;
    showLinkUse(setup.list);
}
// The link budget and the free slots, from the LIST that ends a pass.
void LocalConnection::showLinkUse(const GroupList &list) {
    LinkContext link;link.entryLimit=groupEntryLimit(*m_snapshot);
    size_t used=0,free=0,total=0;
    for(const auto &g:list.groups) {
        if(g.kind!=GroupKind::Subscription) {continue;}
        ++total;
        if(!g.configured) {++free;continue;}
        ++used;
        const bool mine=std::any_of(m_monitorGroups.begin(),m_monitorGroups.end(),[&](const MonitorGroup &m){return m.id==g.id;});
        if(!mine) {link.others.push_back({g.loop,g.divider,g.refs.size()});}
    }
    link.freeSlots=free;
    m_monitor.setLink(std::move(link),used,total);
}

void LocalConnection::pollMonitor() {
    for(auto &g:m_monitorGroups) {
        if(!g.buffer) {continue;}
        const auto sinks=m_monitor.sinks(g.plan.refs);
        GroupSample sample;
        size_t count=0;
        std::array<uint32_t,64> last{};
        // Every queued sample, oldest first; the counter shows what was lost
        // on the way (device skips, the link, a full host buffer).
        while(g.buffer->pop(sample)) {
            if(sample.generation!=g.generation) {continue;}
            if(const auto last_counter=g.counter) {m_monitor.addLost(counterGap(*last_counter,sample.counter));}
            g.counter=sample.counter;
            const auto n=std::min<size_t>(sample.count,sinks.size());
            for(size_t i=0;i<n;++i) {m_monitor.push(sinks[i],int64_t(sample.device_us),sample.values[i]);}
            last=sample.values;count=n;
        }
        // Only the values the newest sample carried.
        for(size_t i=0;i<count;++i) {m_monitor.setLatest(sinks[i],last[i]);}
    }
    m_monitor.endAppend();
}

std::vector<uint8_t> LocalConnection::monitorSubscriptions() const {
    std::vector<uint8_t> ids;
    for(const auto &g:m_monitorGroups) {ids.push_back(g.id);}
    return ids;
}
} // namespace drivelink::gui
