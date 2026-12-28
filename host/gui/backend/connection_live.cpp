// The live half of the Layout detail and the Aux page's status on
// LocalConnection: one subscription group for the shown page's selected
// running node, and Layout's actions.
//
// The group follows the loop-statistics rules: free slots only, after command
// setup and the statistics groups; intent is recorded before SUB_CONFIG so
// close reconciles an unanswered mutation; a slot is cleared or reused only
// when LIST shows it still holds exactly what this GUI configured. One
// mutation at a time; when it completes, the latest selection is applied.
//
// Actions are mutations: RUN is sent once, one at a time, and an unanswered
// one is reported as uncertain, never repeated. A configuration refresh
// follows (paused actions can stage params and set Unsaved).
#include "connection_internal.hpp"
#include "snapshot_util.hpp"
#include <drivelink/protocol/gen/registry.hpp>
#include <drivelink/protocol/gen/type_system.hpp>
#include <QPointer>

namespace drivelink::gui {
namespace {
namespace defs=protocol::defs;
using util::itemOf;
size_t entryLimit(const DeviceSnapshot &s) {return groupEntryLimit(s);}
// What the selection's group was set to on the service executor.
struct LiveSetup {
    uint8_t id=0;
    std::shared_ptr<GroupBuffer> buffer;
    std::string note;
};
QString signature(const QString &key,const std::optional<LivePlan> &plan,uint64_t generation) {
    QString text=QString::number(generation)+"|"+key;
    if(!plan) {return text+"|none";}
    text+=QString("|%1|%2").arg(plan->loop).arg(plan->divider);
    for(const auto &r:plan->refs) {text+=QString("|%1:%2:%3").arg(r.type).arg(r.instance).arg(r.item);}
    return text;
}
}

void LocalConnection::resetLive() {
    m_live.reset();m_liveValues={};m_liveCounter.reset();m_liveSeen.invalidate();
    m_liveAttempt.clear();m_liveNote.clear();m_busClocks.clear();
}

// Live and Monitor change subscription groups one at a time, on a ready
// device with status, and only after command setup and the statistics
// groups of this boot, so group mutations never interleave and the Device
// page keeps its run-time columns.
bool LocalConnection::subsMutable() const {
    if(!m_context || m_closing || m_livePending || m_monitorPending || !m_snapshot || !ready() || !m_snapshot->status) {return false;}
    return m_subsAttempted && !m_subsPending && m_subsGeneration==m_snapshot->generation && !m_setupPending;
}

QString LocalConnection::liveNode() const {
    if(m_page==QLatin1String("layout")) {return m_selected;}
    if(m_page==QLatin1String("auxControllers")) {return m_auxSelected;}
    return {};
}

void LocalConnection::syncLive() {
    auto c=m_context;
    if(!subsMutable()) {return;}
    const auto generation=m_snapshot->generation;
    // Only while a page that shows it is open, so Monitor can use the slot.
    const auto key=liveNode();
    const auto node=parseNodeKey(key);
    std::optional<LivePlan> want;
    if(node) {
        want=livePlan(*m_snapshot,*node,entryLimit(*m_snapshot),
                      (m_page==QLatin1String("auxControllers")?m_auxDrives:m_drives).clock);
    }
    const auto attempt=signature(key,want,generation);
    if(attempt==m_liveAttempt) {return;}
    m_liveAttempt=attempt;
    if(m_live && m_live->generation==generation && want && m_live->plan.loop==want->loop &&
       m_live->plan.divider==want->divider && m_live->plan.refs==want->refs) {
        m_live->key=key;m_live->plan.hidden=want->hidden;emit liveChanged();return;
    }
    if(!want && !m_live && c->subsOf(&OwnedSub::live,generation).empty()) {m_liveNote.clear();emit liveChanged();return;}
    auto session=c->getSession();if(!session) {return;}
    m_livePending=true;
    const QPointer<LocalConnection> self(this);
    try {
        session->async<LiveSetup>([c,session,generation,want] {
            if(c->retired || session->generation()!=generation) {throw Error(ErrorKind::Cancelled,"Connection changed during live setup");}
            Client client(*session);
            const auto groups=client.groups();
            // Our previous groups: keep one exact match to reconfigure, clear
            // the rest (an error keeps the record so close reconciles it).
            std::optional<OwnedSub> reuse;
            for(const auto &o:c->confirmedSubs(&OwnedSub::live,generation,groups)) {
                if(want && !reuse) {reuse=o;continue;}
                withRetry(c,[&]{return client.groupClear(o.id,false);});c->forgetSub(o);
            }
            if(!want) {return LiveSetup{};}
            uint8_t id=0;
            if(reuse) {id=reuse->id;}
            else {
                // Only free slots: another client's subscriptions are never reused.
                const auto free=std::find_if(groups.groups.begin(),groups.groups.end(),
                    [](const Group &g){return g.kind==GroupKind::Subscription && !g.configured;});
                if(free==groups.groups.end()) {return LiveSetup{0,{},"No free subscription slot"};}
                id=free->id;
            }
            const OwnedSub intent{id,want->loop,uint8_t(subSlot(groups,id)->epoch+1),generation,want->refs,{},true};
            auto buffer=c->configureSub(*session,client,intent,want->divider,8,"live","Live");
            return LiveSetup{id,std::move(buffer),{}};
        },[self,c,generation,key,want](std::expected<LiveSetup,Error> result) {
            if(!self || !self->current(c)) {return;}
            self->m_livePending=false;
            if(!self->m_snapshot || self->m_snapshot->generation!=generation) {
                self->resetLive();self->syncLive();self->syncMonitor();emit self->liveChanged();return;
            }
            self->m_liveValues={};self->m_liveCounter.reset();self->m_liveSeen.invalidate();
            if(!result) {
                self->m_live.reset();self->m_liveNote=errorText(result.error());
            } else if(result->buffer) {
                self->m_live=LiveGroup{key,*want,generation,result->id,std::move(result->buffer)};
                self->m_liveNote.clear();self->m_liveSeen.start();
            } else {
                self->m_live.reset();self->m_liveNote=QString::fromStdString(result->note);
            }
            self->m_monitorListStale=true;
            self->syncLive();self->syncMonitor();
            emit self->liveChanged();
        });
    } catch(const Error &e) {m_livePending=false;m_liveNote=errorText(e);emit liveChanged();}
}

void LocalConnection::pollLive() {
    if(!m_live || !m_live->buffer || !m_snapshot) {return;}
    bool changed=false;
    GroupSample sample;
    if(m_live->buffer->latest(sample) && sample.generation==m_live->generation &&
       (!m_liveCounter || *m_liveCounter!=sample.counter)) {
        m_liveCounter=sample.counter;m_liveSeen.restart();changed=true;
        m_liveValues.values.assign(sample.values.begin(),sample.values.begin()+std::min<size_t>(sample.count,sample.values.size()));
    }
    // Fresh while samples keep arriving: about a second, or three sample
    // periods for a slow loop.
    qint64 window=1000;
    if(const auto loop=std::find_if(m_snapshot->info.loops.begin(),m_snapshot->info.loops.end(),[&](const LoopInfo &l){return l.id==m_live->plan.loop;});
       loop!=m_snapshot->info.loops.end() && loop->rate_hz) {
        window=std::max<qint64>(window,qint64(3000)*m_live->plan.divider/loop->rate_hz);
    }
    const bool fresh=!m_liveValues.values.empty() && m_liveSeen.isValid() && m_liveSeen.elapsed()<=window;
    if(fresh!=m_liveValues.fresh) {m_liveValues.fresh=fresh;changed=true;}
    const auto &catalogue=hardwareCatalogue();
    const bool clocks=changed && catalogue && m_snapshot && storeClocks(*catalogue,*m_snapshot,m_live->plan,m_liveValues,m_busClocks);
    if(clocks) {updateHardware();}
    if(changed) {emit liveChanged();}
    if(clocks) {emit this->changed();}
}

std::pair<const LivePlan *,const LiveValues *> LocalConnection::liveOf(const QString &key) const {
    if(!m_live || !m_snapshot || m_live->key!=key || m_live->generation!=m_snapshot->generation) {return {};}
    return {&m_live->plan,&m_liveValues};
}
QString LocalConnection::liveNoteOf(const QString &key,InstanceKey node) const {
    if(const auto why=notRunning(*m_snapshot,node);!why.isEmpty()) {return why;}
    const auto *values=liveOf(key).second;
    if(!values) {return m_liveNote.isEmpty()?tr("Waiting for telemetry"):tr("Telemetry unavailable: %1").arg(m_liveNote);}
    if(values->fresh) {return {};}
    return values->values.empty()?tr("Waiting for the first sample"):tr("Telemetry unavailable: samples stopped arriving");
}

QVariantMap LocalConnection::live() const {
    QVariantMap result;
    if(!ready() || !m_snapshot) {return result;}
    const auto node=parseNodeKey(m_selected);
    if(!node || !anyEntry(*m_snapshot,*node)) {return result;}
    const auto [plan,values]=liveOf(m_selected);
    result["note"]=liveNoteOf(m_selected,*node);result["telemetry"]=values && values->fresh;result["hidden"]=plan?plan->hidden:0;
    result["entries"]=int(entryLimit(*m_snapshot));
    if(node->first==defs::kLoopTypeId) {
        result["statistics"]=loopStatistics(*m_snapshot,node->second,plan,values);
    } else {
        result["signals"]=signalRows(*m_snapshot,*node,plan,values);
        result["sources"]=sourceStates(*m_snapshot,*node,plan,values);
    }
    return result;
}

QVariantMap LocalConnection::actionResults() const {
    QVariantMap result;
    for(auto it=m_actionResults.begin();it!=m_actionResults.end();++it) {result[it.key()]=it.value();}
    return result;
}

void LocalConnection::updateActions() {
    QVariantList rows;
    const auto node=parseNodeKey(m_selected);
    if(ready() && m_snapshot && node && anyEntry(*m_snapshot,*node)) {
        // Each row with its last outcome; one action runs at a time.
        for(const auto &row:actionRows(*m_snapshot,*node,armState()==1 || m_arming,actionCommon(),!m_actionRunning.isEmpty())) {
            auto map=row.toMap();const auto key=map["key"].toString();
            map["running"]=key==m_actionRunning;map["result"]=m_actionResults.value(key);
            rows<<map;
        }
    }
    m_actions.update(rows);
}

QString LocalConnection::actionCommon() const {
    if(const auto common=commonBlock();!common.isEmpty()) {return common;}
    if(m_expectReboot) {return tr("The device is rebooting");}
    // RUN is exclusive through an agent (calibration actions included).
    return exclusiveBlocked();
}

QVariantMap LocalConnection::checkAction(const QString &key,const QStringList &args,const QString &blobHex) const {
    const auto ref=parseItemKey(key);
    const auto *item=ready() && m_snapshot && ref?itemOf(*m_snapshot,*ref):nullptr;
    if(!ref || !item || item->descriptor.kind!=ItemKind::Action) {return {{"problem",tr("Unknown action")},{"field",-1}};}
    const auto &d=item->descriptor;
    const bool armed=armState()==1 || m_arming;
    const auto blocked=actionBlock(*m_snapshot,{ref->type,ref->instance},d,armed,actionCommon(),!m_actionRunning.isEmpty());
    if(!blocked.isEmpty()) {return {{"problem",blocked},{"field",-1},{"blocked",true}};}
    const auto parsed=parseActionArgs(d,args);
    if(!parsed.problem.isEmpty()) {return {{"problem",parsed.problem},{"field",parsed.field}};}
    if(d.blob_direction==BlobDir::In || d.blob_direction==BlobDir::Both) {
        const auto blob=parseHexBlob(blobHex);
        if(!blob.bytes) {return {{"problem",blob.problem},{"field",-2}};}
    }
    return {{"problem",QString()},{"field",-1}};
}

void LocalConnection::runAction(const QString &key,const QStringList &args,const QString &blobHex) {
    const auto ref=parseItemKey(key);
    const auto *item=ready() && m_snapshot && ref?itemOf(*m_snapshot,*ref):nullptr;
    if(!ref || !item || item->descriptor.kind!=ItemKind::Action) {return;}
    // Refused locally (nothing sent) when blocked or the input does not parse.
    if(const auto check=checkAction(key,args,blobHex);!check["problem"].toString().isEmpty()) {
        m_actionResults[key]={{"state",check["blocked"].toBool()?"refused":"invalid"},{"text",check["problem"]},{"field",check["field"]}};
        emit changed();return;
    }
    const auto &d=item->descriptor;
    const auto parsed=parseActionArgs(d,args);
    std::vector<uint8_t> blob;
    if(d.blob_direction==BlobDir::In || d.blob_direction==BlobDir::Both) {
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): checkAction() above refuses a blob that does not parse
        const auto bytes=*parseHexBlob(blobHex).bytes;
        blob.assign(bytes.begin(),bytes.end());
    }
    auto c=m_context;auto session=c?c->getSession():nullptr;
    if(!session) {return;}
    const QPointer<LocalConnection> self(this);
    const auto generation=m_snapshot->generation;const auto descriptor=d;const auto target=*ref;
    m_actionRunning=key;m_actionResults[key]={{"state","running"},{"text",tr("Running…")}};emit changed();
    try {
        Client(*session).async([target,bits=parsed.bits,blob=std::move(blob)](Client &client) {
            return client.action(target,bits,blob);
        },[self,c,key,generation,descriptor](std::expected<ActionResult,Error> result) {
            if(!self || !self->current(c)) {return;}
            self->m_actionRunning.clear();
            const bool sameBoot=self->m_snapshot && self->m_snapshot->generation==generation;
            if(!result) {
                const auto &e=result.error();
                if(e.outcome_unknown) {
                    self->m_actionResults[key]={{"state","uncertain"},
                        {"text",tr("No reply in time; the action may have run. It was not retried.")}};
                    self->refreshConfig();
                } else {
                    self->m_actionResults[key]={{"state","refused"},{"text",errorText(e)}};
                }
            } else if(!sameBoot) {
                // The reply proves it ran; its results belong to the previous boot.
                self->m_actionResults[key]={{"state","ok"},{"text",tr("Ran; the device has since rebooted")},{"rebooted",true}};
            } else {
                const auto blobOut=descriptor.blob_direction==BlobDir::Out || descriptor.blob_direction==BlobDir::Both;
                const QByteArray bytes(reinterpret_cast<const char *>(result->blob.data()),qsizetype(result->blob.size()));
                QVariantMap done{{"state","ok"},{"text",tr("Done")},{"values",actionResultRows(descriptor,result->values)}};
                if(blobOut) {done["blobHex"]=hexText(bytes);done["blobSize"]=int(bytes.size());}
                self->m_actionResults[key]=done;
                self->refreshConfig();
            }
            emit self->changed();
        });
    } catch(const Error &e) {
        m_actionRunning.clear();m_actionResults[key]={{"state","refused"},{"text",errorText(e)}};emit changed();
    }
}
} // namespace drivelink::gui
