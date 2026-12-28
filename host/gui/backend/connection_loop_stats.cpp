// The loop statistics on LocalConnection: one subscription group per loop with its run times,
// which feeds the Device page's loop table and Layout's budgets. Free slots only, after command
// setup; setupLoopStats() stays apart from Context::configureSub(), whose errors differ.
#include "connection_internal.hpp"
#include <drivelink/buffers.hpp>
#include <drivelink/protocol/gen/registry.hpp>
#include <drivelink/protocol/gen/type_loop.hpp>
#include <QPointer>

namespace drivelink::gui {
namespace {
namespace defs=protocol::defs;
}
// The setup on the service executor, one group mutation at a time.
struct LocalConnection::LoopStatsSetup {
    // Why a loop has no run time: a text of ours, or the device's refusal.
    struct Note { std::string text; std::optional<Error> error; };
    using Notes=std::map<uint8_t,Note>;

    std::shared_ptr<Context> c;
    std::shared_ptr<Session> session;
    std::shared_ptr<const DeviceSnapshot> snapshot;
    // Groups this GUI configured before an unrequested loss of the same
    // device; an exact match (id, loop, epoch, refs) can only be ours.
    std::vector<StaleSub> stale;

    Notes run() const;
private:
    [[nodiscard]] bool described() const;
    bool releaseStale(Client &client,const GroupList &groups) const;
    void configure(Client &client,const LoopInfo &loop,const Group &slot) const;
    // Of the statistics record this setup made for a slot.
    [[nodiscard]] bool isRecord(const OwnedSub &o,uint8_t id) const {return o.statistics() && o.generation==snapshot->generation && o.id==id;}
};
bool LocalConnection::LoopStatsSetup::described() const {
    const auto type=snapshot->types.find(defs::kLoopTypeId);
    return type!=snapshot->types.end() && type->second.items.contains(defs::loop::kLastRunUs) &&
        type->second.items.contains(defs::loop::kMaxRunUs);
}
LocalConnection::LoopStatsSetup::Notes LocalConnection::LoopStatsSetup::run() const {
    Notes notes;
    if(!described()) {
        for(const auto &loop:snapshot->info.loops) {notes[loop.id]={"The device describes no run-time signals",{}};}
        return notes;
    }
    Client client(*session);
    auto groups=client.groups();
    if(releaseStale(client,groups)) {groups=client.groups();}
    // Only free slots: another client's subscriptions are never reused.
    std::vector<Group> free;
    for(const auto &g:groups.groups) {if(g.kind==GroupKind::Subscription && !g.configured) {free.push_back(g);}}
    size_t next=0;
    for(const auto &loop:snapshot->info.loops) {
        if(c->retired || session->generation()!=snapshot->generation) {throw Error(ErrorKind::Cancelled,"Connection changed during loop statistics setup");}
        if(next>=free.size()) {notes[loop.id]={"No free subscription slot",{}};continue;}
        try {configure(client,loop,free[next++]);}
        catch(const Error &e) {
            // One loop's refusal leaves only that loop without run time.
            if(e.kind==ErrorKind::Cancelled || e.kind==ErrorKind::Connection) {throw;}
            notes[loop.id]={{},e};
        }
    }
    return notes;
}
// Whether a slot became free.
bool LocalConnection::LoopStatsSetup::releaseStale(Client &client,const GroupList &groups) const {
    bool released=false;
    for(const auto &g:groups.groups) {
        const bool ours=std::any_of(stale.begin(),stale.end(),[&](const StaleSub &o) {
            return g.kind==GroupKind::Subscription && g.configured && g.id==o.id && g.loop==o.loop &&
                g.epoch==o.epoch && g.refs==o.refs;
        });
        if(!ours) {continue;}
        try {client.groupClear(g.id,false);released=true;}
        catch(const Error &e) {if(e.kind==ErrorKind::Cancelled || e.kind==ErrorKind::Connection) {throw;}}
    }
    return released;
}
void LocalConnection::LoopStatsSetup::configure(Client &client,const LoopInfo &loop,const Group &slot) const {
    const auto id=slot.id;
    const std::vector<Ref> refs{{defs::kLoopTypeId,loop.id,defs::loop::kLastRunUs},
                                {defs::kLoopTypeId,loop.id,defs::loop::kMaxRunUs}};
    const auto divider=uint16_t(std::clamp<uint32_t>(loop.rate_hz/10,1,65535));
    // Record intent first, as for command groups: close reconciles
    // the exact configuration even if this reply never arrives.
    {std::lock_guard lock(c->mutex);c->subs.push_back({id,loop.id,uint8_t(slot.epoch+1),snapshot->generation,refs,{}});}
    GroupMutation configured;
    // Busy/Withdrawn guarantees no change (the loop missed its
    // claim window), so these informative groups retry.
    try {configured=withRetry(c,[&]{return client.subConfigure(id,loop.id,divider,refs);});}
    catch(const Error &e) {
        if(!e.outcome_unknown) {
            std::lock_guard lock(c->mutex);
            std::erase_if(c->subs,[&](const auto &o){return isRecord(o,id);});
        }
        throw;
    }
    if(configured.generation!=snapshot->generation) {
        c->releaseStray(client,{id,loop.id,configured.epoch,configured.generation,refs,{}});
        throw Error(ErrorKind::Cancelled,"Device rebooted during loop statistics setup");
    }
    // CONFIG enables the group; another mutation would advance its epoch.
    auto buffer=session->subscribeBuffer(id,configured.epoch,refs.size(),8,configured.generation);
    std::lock_guard lock(c->mutex);
    const auto owned=std::find_if(c->subs.begin(),c->subs.end(),[&](const auto &o){return isRecord(o,id);});
    if(owned==c->subs.end() || c->retired) {throw Error(ErrorKind::Cancelled,"Loop statistics ownership was invalidated");}
    owned->epoch=configured.epoch;owned->buffer=std::move(buffer);
    // The free slot now holds exactly this configuration: a stale
    // record of another kind for it can no longer match it.
    std::erase_if(c->subs,[&](const auto &o){return !o.statistics() && o.generation==snapshot->generation && o.id==id;});
}

void LocalConnection::setupLoopStats() {
    auto c=m_context;auto session=c->getSession();const auto snapshot=m_snapshot;
    m_subsPending=true;m_subsAttempted=true;m_subsGeneration=snapshot->generation;m_subsNote.clear();
    const QPointer<LocalConnection> self(this);
    LoopStatsSetup setup{c,session,snapshot,{}};
    if(m_staleId==deviceId()) {setup.stale=std::move(m_staleSubs);}
    m_staleSubs.clear();m_staleId.clear();
    try {
        session->async<LoopStatsSetup::Notes>([setup=std::move(setup)] {return setup.run();},[self,c](std::expected<LoopStatsSetup::Notes,Error> result) {
            if(!self || !self->current(c)) {return;}
            self->m_subsPending=false;
            if(self->m_snapshot && self->m_snapshot->generation!=self->m_subsGeneration) {self->refresh(c);return;}
            // The selection's and Monitor's groups take slots only after the statistics groups.
            self->m_monitorListStale=true;
            self->syncLive();self->syncMonitor();
            // Run time is informative: a setup failure leaves the column empty
            // with its reason and never blocks the connection.
            if(!result) {self->loopStatsFailed(*c,result.error());}
            else {
                for(const auto &[loop,note]:*result) {
                    self->m_loops.setRunTime(loop,std::nullopt,note.error?errorText(*note.error):QString::fromStdString(note.text));
                }
            }
            emit self->changed();
        });
    } catch(const Error &e) {m_subsPending=false;m_subsNote=errorText(e);}
}
// The setup failed as a whole: the loops without a group of ours show why.
void LocalConnection::loopStatsFailed(Context &c,const Error &error) {
    m_subsNote=errorText(error);
    std::vector<uint8_t> owned;
    {
        std::lock_guard lock(c.mutex);
        for(const auto &o:c.subs) {if(o.buffer && o.statistics()) {owned.push_back(o.loop);}}
    }
    for(const auto &loop:m_snapshot->info.loops) {
        if(std::find(owned.begin(),owned.end(),loop.id)==owned.end()) {m_loops.setRunTime(loop.id,std::nullopt,m_subsNote);}
    }
}
void LocalConnection::pollLoopStats() {
    if(!m_context) {return;}
    std::vector<std::pair<uint8_t,std::shared_ptr<GroupBuffer>>> buffers;
    {
        std::lock_guard lock(m_context->mutex);
        for(const auto &o:m_context->subs) {if(o.buffer && o.statistics()) {buffers.emplace_back(o.loop,o.buffer);}}
    }
    for(const auto &[loop,buffer]:buffers) {
        GroupSample sample;
        if(buffer->latest(sample) && sample.count>=2) {
            m_loops.setRunTime(loop,LoopRunTime{sample.values[0],sample.values[1],sample.counter});
        }
    }
    QHash<int,double> budgets;
    for(int i=0;i<m_loops.rowCount();++i) {
        const auto row=m_loops.index(i);
        if(row.data(LoopTable::HasRunTime).toBool()) {budgets.insert(row.data(LoopTable::LoopId).toInt(),row.data(LoopTable::Budget).toDouble());}
    }
    m_layoutTree.setBudgets(budgets);
}
} // namespace drivelink::gui
