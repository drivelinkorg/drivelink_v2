#include "layout_model.hpp"
#include "device_models.hpp"
#include "snapshot_util.hpp"
#include <drivelink/protocol/gen/registry.hpp>
#include <drivelink/protocol/gen/type_loop.hpp>
#include <drivelink/protocol/gen/type_system.hpp>
#include <QCoreApplication>
#include <algorithm>
#include <bit>
#include <charconv>
#include <map>
#include <set>

namespace drivelink::gui {
namespace defs=protocol::defs;
namespace loopdefs=protocol::defs::loop;
namespace {
// The device keeps link settings where its board offers a UART link; an
// unknown board, where its running link is one.
bool uartLinkOffered(const DeviceInfo &info) {
    const auto *board=info.matchingBoard();
    return board ? hwcaps::offersUartLink(*board) : !info.usbLink();
}
using util::tr, util::str, util::flag, util::typeOf, util::itemOf, util::paramBits, util::paramBitsOf, util::signalNamed;
QString label(const ModelInstance &e) { return str(e.instance.label); }
// The generated `<name>.value` signal of a source param.
const ModelItem *sourceValue(const ModelType &type, const ItemDescriptor &param) {
    return signalNamed(type,param.name+".value");
}
// Wiring/source values render as their target; everything else as a value.
QString displayValue(const DeviceSnapshot &s, const ModelItem &item, uint32_t bits) {
    if(item.descriptor.isSource()) {return sourceText(s,bits);}
    if(isWiring(item.descriptor)) {return wiringText(s,bits);}
    return formatValue(item,bits);
}
// A limit as the device checks layout ops against it: the pending value, else
// the running one.
uint32_t limitParam(const DeviceSnapshot &s, uint16_t id) {
    return paramBitsOf(s.pending_system_params,id).value_or(paramBitsOf(s.system_params,id).value_or(0));
}
bool loopRealtime(const ModelInstance &loop) {
    const auto bits=paramBits(&loop,loopdefs::kRealtime);return bits && *bits;
}
uint32_t loopRate(const ModelInstance &loop) {
    return paramBits(&loop,loopdefs::kRateHz).value_or(0);
}
} // namespace

QString nodeKey(uint8_t t,uint8_t i) { return QString::number(t)+":"+QString::number(i); }
QString itemKey(uint8_t t,uint8_t i,uint16_t id) { return nodeKey(t,i)+":"+QString::number(id); }
std::optional<InstanceKey> parseNodeKey(const QString &key) {
    const auto parts=key.split(':');if(parts.size()!=2) {return std::nullopt;}
    bool a=false,b=false;const auto t=parts[0].toUInt(&a),i=parts[1].toUInt(&b);
    if(!a || !b || t>255 || i>255) {return std::nullopt;}
    return InstanceKey{uint8_t(t),uint8_t(i)};
}
std::optional<Ref> parseItemKey(const QString &key) {
    const auto parts=key.split(':');if(parts.size()!=3) {return std::nullopt;}
    bool a=false,b=false,c=false;const auto t=parts[0].toUInt(&a),i=parts[1].toUInt(&b),id=parts[2].toUInt(&c);
    if(!a || !b || !c || t>255 || i>255 || id>65535) {return std::nullopt;}
    return Ref{uint8_t(t),uint8_t(i),uint16_t(id)};
}

bool isWiring(const ItemDescriptor &d) { return d.kind==ItemKind::Param && !d.ref.empty(); }
bool isGpio(const ItemDescriptor &d) { return d.kind==ItemKind::Param && flag(d,defs::ItemFlag::Gpio); }
// A peripheral unit (multi_controller/D-87). The descriptor does not say which peripheral it
// names, so it shows as a number.
bool isUnit(const ItemDescriptor &d) { return d.kind==ItemKind::Param && flag(d,defs::ItemFlag::HwUnit); }

QString formatValue(const ModelItem &item,uint32_t bits) {
    const auto &d=item.descriptor;
    if(isGpio(d) && bits==defs::kNoGpio) {return tr("No pin");}
    if(isUnit(d) && bits==defs::kNoUnit) {return tr("No unit");}
    switch(d.value_type) {
    case ValueType::Bool:return bits?tr("On"):tr("Off");
    case ValueType::Enum: {
        for(const auto &e:item.enums) {if(e.value==uint8_t(bits)) {return str(e.name);}}
        return QString::number(bits&0xFF);
    }
    case ValueType::F32: {
        const float f=std::bit_cast<float>(bits);char text[32];
        const auto r=std::to_chars(text,text+sizeof text,f);
        return QString::fromLatin1(text,int(r.ptr-text));
    }
    case ValueType::I32:return QString::number(std::bit_cast<int32_t>(bits));
    case ValueType::U8:return QString::number(bits&0xFF);
    case ValueType::U16:return QString::number(bits&0xFFFF);
    default:return QString::number(bits);
    }
}
ParsedValue parseValueText(const ModelItem &item,const QString &input) {
    const auto text=input.trimmed();
    const auto &d=item.descriptor;
    if(isGpio(d) && (text.isEmpty() || text.compare(tr("No pin"),Qt::CaseInsensitive)==0 || text=="-")) {
        return {defs::kNoGpio,{}};
    }
    if(isUnit(d) && (text.isEmpty() || text.compare(tr("No unit"),Qt::CaseInsensitive)==0 || text=="-")) {
        return {defs::kNoUnit,{}};
    }
    if(text.isEmpty()) {return {std::nullopt,tr("Enter a value")};}
    if(d.value_type==ValueType::Enum) {
        for(const auto &e:item.enums) {if(str(e.name)==text) {return {e.value,{}};}}
    }
    if(d.value_type==ValueType::Bool) {
        if(text.compare(tr("On"),Qt::CaseInsensitive)==0) {return {1,{}};}
        if(text.compare(tr("Off"),Qt::CaseInsensitive)==0) {return {0,{}};}
    }
    try {
        return {parseValue(d,text.toStdString(),item.enums),{}};
    } catch(const Error &) {
        switch(d.value_type) {
        case ValueType::F32:return {std::nullopt,tr("Enter a finite number")};
        case ValueType::I32:return {std::nullopt,tr("Enter a whole number")};
        case ValueType::Enum:return {std::nullopt,tr("Choose one of the listed values")};
        case ValueType::Bool:return {std::nullopt,tr("Enter on or off")};
        default:return {std::nullopt,tr("Enter a whole number from 0 to %1").arg(
            d.value_type==ValueType::U8?255:d.value_type==ValueType::U16?65535:4294967295.0,0,'f',0)};
        }
    }
}
QString rangeText(const ModelItem &item) {
    const auto &d=item.descriptor;
    if(d.value_type==ValueType::Bool || d.value_type==ValueType::Enum || isWiring(d) || d.isSource()) {return {};}
    if(!d.has_min && !d.has_max) {return {};}
    const auto unit=d.unit.empty()?QString():" "+str(d.unit);
    const auto lo=d.has_min?formatValue(item,d.min_bits):QString::fromUtf8("−∞");
    const auto hi=d.has_max?formatValue(item,d.max_bits):QString::fromUtf8("∞");
    return lo+QString::fromUtf8(" … ")+hi+unit;
}

namespace {
template<class Map> const ModelInstance *entryIn(const Map &entries,InstanceKey k) {
    const auto it=entries.find(k);return it==entries.end()?nullptr:&it->second;
}
}
const ModelInstance *pendingEntry(const DeviceSnapshot &s,InstanceKey k) {return entryIn(s.pending,k);}
const ModelInstance *configuredEntry(const DeviceSnapshot &s,InstanceKey k) {return entryIn(s.configured,k);}
const ModelInstance *anyEntry(const DeviceSnapshot &s,InstanceKey k) {
    if(const auto *p=pendingEntry(s,k)) {return p;}
    return configuredEntry(s,k);
}
QString typeName(const DeviceSnapshot &s,uint8_t type) {
    const auto *t=typeOf(s,type);return t?str(t->descriptor.name):tr("type %1").arg(type);
}
QString loopName(const DeviceSnapshot &s,uint8_t loop) {
    if(const auto *e=anyEntry(s,{defs::kLoopTypeId,loop})) {return label(*e);}
    return tr("loop %1").arg(loop);
}
QString healthText(uint8_t state) {
    switch(state) {
    case 0:return tr("running");case 1:return tr("failed");case 2:return tr("invalid");
    case 3:return tr("dependency missing");case 4:return tr("offline");case 0xFF:return tr("pending");
    default:return tr("state %1").arg(state);
    }
}
QString pendingState(const DeviceSnapshot &s,InstanceKey k) {
    const auto *c=configuredEntry(s,k);const auto *p=pendingEntry(s,k);
    if(p && !c) {return "add";}
    if(c && !p) {return "remove";}
    if(!c || !p) {return {};}
    if(c->instance.label!=p->instance.label) {return "label";}
    for(const auto &[id,v]:p->params) {
        const auto it=c->params.find(id);
        if(it==c->params.end() || valueBits(it->second)!=valueBits(v)) {return "change";}
    }
    return {};
}

QString wiringText(const DeviceSnapshot &s,uint32_t value) {
    if(value==defs::kUnwired) {return tr("Not wired");}
    if(!defs::isWiringRef(value)) {return QString("0x%1").arg(value,8,16,QChar('0'));}
    const InstanceKey k{defs::wiringRefType(value),defs::wiringRefInstance(value)};
    if(const auto *e=anyEntry(s,k)) {return label(*e);}
    return tr("%1 #%2 (not in the layout)").arg(typeName(s,k.first)).arg(k.second);
}
QString sourceText(const DeviceSnapshot &s,uint32_t value) {
    if(value==0) {return tr("Not connected");}
    const InstanceKey k{defs::sourceRefType(value),defs::sourceRefInstance(value)};
    const auto id=defs::sourceRefId(value);
    const auto *item=itemOf(s,k.first,id);
    const auto itemName=item?str(item->descriptor.name):QString("0x%1").arg(id,4,16,QChar('0'));
    if(const auto *e=anyEntry(s,k)) {return label(*e)+"."+itemName;}
    return tr("%1 #%2 (not in the layout)").arg(typeName(s,k.first)).arg(k.second)+"."+itemName;
}

std::vector<LoopChoice> loopChoices(const DeviceSnapshot &s,uint8_t type) {
    const auto *t=typeOf(s,type);const uint8_t mask=t?t->descriptor.loop_mask:0;
    std::vector<LoopChoice> result;
    for(const auto &[k,e]:s.pending) {
        if(k.first!=defs::kLoopTypeId) {continue;}
        LoopChoice c{k.second,label(e),loopRate(e),loopRealtime(e),false};
        c.compatible=(c.realtime && (mask&uint8_t(defs::LoopClass::Realtime))) ||
                     (!c.realtime && (mask&uint8_t(defs::LoopClass::NonRealtime)));
        result.push_back(c);
    }
    return result; // std::map order: ascending loop id
}
std::optional<uint8_t> defaultLoop(const DeviceSnapshot &s,uint8_t type) {
    for(const auto &c:loopChoices(s,type)) {if(c.compatible) {return c.id;}}
    return std::nullopt;
}
QString typeNeed(uint8_t mask) {
    const bool rt=mask&uint8_t(defs::LoopClass::Realtime),other=mask&uint8_t(defs::LoopClass::NonRealtime);
    if(rt && other) {return tr("any loop");}
    if(rt) {return tr("needs a real-time loop");}
    if(other) {return tr("not in a real-time loop");}
    return tr("runs in no loop");
}

QString removeBlocker(const DeviceSnapshot &s,InstanceKey target) {
    QStringList users;
    if(target.first==defs::kLoopTypeId) {
        for(const auto &[k,e]:s.pending) {
            if(k.first!=defs::kLoopTypeId && e.instance.loop==target.second) {users<<label(e);}
        }
        if(users.isEmpty()) {return {};}
        return (users.size()==1?tr("%1 still runs in this loop; move or remove it first")
                               :tr("%1 still run in this loop; move or remove them first")).arg(users.join(", "));
    }
    const auto wired=defs::wiringRef(target.first,target.second);
    for(const auto &[k,e]:s.pending) {
        if(k==target) {continue;}
        const auto *t=typeOf(s,k.first);if(!t) {continue;}
        for(const auto &[id,v]:e.params) {
            const auto it=t->items.find(id);if(it==t->items.end()) {continue;}
            const auto &d=it->second.descriptor;const auto bits=valueBits(v);
            if(isWiring(d) && bits==wired) {
                users<<tr("%1 is wired to it (%2)").arg(label(e),str(d.name));
            } else if(d.isSource() && bits && defs::sourceRefType(bits)==target.first &&
                      defs::sourceRefInstance(bits)==target.second) {
                users<<tr("%1 reads it as a source (%2)").arg(label(e),str(d.name));
            }
        }
    }
    if(users.isEmpty()) {return {};}
    return users.join("; ")+tr("; rewire or disconnect first");
}

std::vector<Candidate> wiringCandidates(const DeviceSnapshot &s,InstanceKey consumer,const ItemDescriptor &param) {
    std::vector<Candidate> result{{defs::kUnwired,tr("Not wired"),{},{},true}};
    const auto *self=anyEntry(s,consumer);
    for(const auto &[k,e]:s.pending) {
        if(k==consumer || k.first==defs::kLoopTypeId) {continue;}
        const auto *t=typeOf(s,k.first);
        if(!t || !defs::matchesWiringTarget(t->descriptor.name.c_str(),param.ref.c_str())) {continue;}
        Candidate c{defs::wiringRef(k.first,k.second),label(e),
                    str(t->descriptor.name)+QString::fromUtf8(" · ")+loopName(s,e.instance.loop),{},true};
        if(self && e.instance.loop!=self->instance.loop) {
            c.enabled=false;
            c.reason=tr("%1 loop; %2 runs in %3").arg(loopName(s,e.instance.loop),label(*self),loopName(s,self->instance.loop));
        }
        result.push_back(c);
    }
    return result;
}
std::vector<Candidate> sourceCandidates(const DeviceSnapshot &s,InstanceKey consumer,const ItemDescriptor &param) {
    std::vector<Candidate> result{{0,tr("Disconnect"),{},{},true}};
    const auto *ct=typeOf(s,consumer.first);if(!ct) {return result;}
    const auto *value=sourceValue(*ct,param);if(!value) {return result;}
    const auto want=value->descriptor.value_type;
    for(const auto &[k,e]:s.pending) {
        if(k==consumer) {continue;}
        const auto *t=typeOf(s,k.first);if(!t) {continue;}
        const auto *loop=pendingEntry(s,{defs::kLoopTypeId,e.instance.loop});
        const auto where=k.first==defs::kLoopTypeId?str(t->descriptor.name)
            :loopName(s,e.instance.loop)+(loop?QString::fromUtf8(" · %1 Hz").arg(loopRate(*loop)):QString());
        for(const auto &[id,item]:t->items) {
            const auto &d=item.descriptor;
            if((d.kind!=ItemKind::Signal && d.kind!=ItemKind::Input) || d.value_type!=want) {continue;}
            result.push_back({defs::sourceRef(k.first,k.second,id),label(e)+"."+str(d.name),
                              str(t->descriptor.name)+QString::fromUtf8(" · ")+where,{},true});
        }
    }
    return result;
}

std::vector<PendingChange> pendingChanges(const DeviceSnapshot &s,bool safeMode,bool pendingReboot) {
    std::vector<PendingChange> result;
    // System settings: only reboot_required params can be pending.
    for(const auto &[id,v]:s.pending_system_params) {
        const auto *item=itemOf(s,defs::kSystemTypeId,id);
        const auto running=s.system_params.find(id);
        if(!item || running==s.system_params.end() || !flag(item->descriptor,defs::ItemFlag::RebootRequired)) {continue;}
        const auto from=valueBits(running->second),to=valueBits(v);
        if(from==to || (safeMode && !pendingReboot)) {continue;}
        const auto fromText=formatValue(*item,from),toText=formatValue(*item,to);
        result.push_back({"param",itemKey(defs::kSystemTypeId,0,id),"system."+str(item->descriptor.name),fromText,toText,
                          safeMode?tr("Safe mode runs %1 · %2 after a normal boot").arg(fromText,toText):QString()});
    }
    std::set<InstanceKey> keys;
    for(const auto &[k,e]:s.configured) {keys.insert(k);}
    for(const auto &[k,e]:s.pending) {keys.insert(k);}
    for(const auto &k:keys) {
        const auto *c=configuredEntry(s,k);const auto *p=pendingEntry(s,k);
        const auto *t=typeOf(s,k.first);
        const bool loop=k.first==defs::kLoopTypeId;
        const auto key=nodeKey(k.first,k.second);
        if(p && !c) {
            result.push_back({"add",key,label(*p),{},loop?tr("new loop"):
                tr("%1 in %2").arg(typeName(s,k.first),loopName(s,p->instance.loop)),{}});
        } else if(c && !p) {
            result.push_back({"remove",key,label(*c),loop?tr("loop"):typeName(s,k.first),tr("removed"),{}});
            continue;
        // NOLINTNEXTLINE(clang-analyzer-core.NonNullParamChecker): a key comes from one of the layouts, so both are set here
        } else if(c->instance.label!=p->instance.label) {
            result.push_back({"label",key,label(*p),label(*c),label(*p),{}});
        }
        if(!t) {continue;}
        for(const auto &[id,v]:p->params) {
            const auto it=t->items.find(id);if(it==t->items.end()) {continue;}
            const auto bits=valueBits(v);
            std::optional<uint32_t> before;
            if(c) {before=paramBits(c,id);}
            else {before=it->second.descriptor.default_bits;}
            if(before && *before==bits) {continue;}
            result.push_back({"param",itemKey(k.first,k.second,id),label(*p)+"."+str(it->second.descriptor.name),
                              before?(c?displayValue(s,it->second,*before):tr("default")):QString(),
                              displayValue(s,it->second,bits),{}});
        }
    }
    return result;
}

LayoutCounts layoutCounts(const DeviceSnapshot &s) {
    LayoutCounts n;
    for(const auto &[k,e]:s.pending) {if(k.first==defs::kLoopTypeId) {++n.loops;} else {++n.instances;}}
    n.loopLimit=int(limitParam(s,defs::system::kLimitsLoops));
    n.instanceLimit=int(limitParam(s,defs::system::kLimitsInstances));
    return n;
}

QString gpioOwner(const DeviceSnapshot &s,Ref self,uint32_t pin) {
    if(pin==defs::kNoGpio) {return {};}
    for(const auto &[k,e]:s.pending) {
        const auto *t=typeOf(s,k.first);if(!t) {continue;}
        for(const auto &[id,v]:e.params) {
            if(k.first==self.type && k.second==self.instance && id==self.item) {continue;}
            const auto it=t->items.find(id);
            if(it==t->items.end() || !isGpio(it->second.descriptor) || valueBits(v)!=pin) {continue;}
            return tr("%1 (%2)").arg(label(e),str(it->second.descriptor.name));
        }
    }
    return {};
}
static QString boardPinName(const DeviceInfo &info,uint32_t pin) {
    const auto *board=info.matchingBoard();
    if(!board || pin>=defs::kNoGpio) {return {};}
    const auto *label=hwcaps::pinLabel(*board,static_cast<uint8_t>(pin));
    return label ? QString::fromUtf8(label) : QString();
}
QString layoutRefusal(const DeviceSnapshot &s,const Error &e,std::optional<Ref> item,
                      std::optional<uint32_t> value,std::optional<InstanceKey> removed) {
    if(e.kind==ErrorKind::Rejected) {
        using D=defs::Detail;
        if(D(e.detail)==D::GpioConflict && item && value) {
            const auto owner=gpioOwner(s,*item,*value);
            if(!owner.isEmpty()) {
                const auto pin=boardPinName(s.info,*value);
                return pin.isEmpty() ? tr("GPIO %1 is already used by %2").arg(*value).arg(owner)
                                     : tr("%1 is already used by %2").arg(pin,owner);
            }
        }
        // A pin of a PSRAM group that this device closed at boot (V6).
        if(D(e.detail)==D::GpioNotAllowed && value && *value<defs::kNoGpio) {
            const auto *board=s.info.matchingBoard();
            const auto pin=static_cast<uint8_t>(*value);
            if(board && (hwcaps::pinGroup(*board,pin)&s.info.closed_groups)) {
                return tr("GPIO %1 is used by this board's PSRAM").arg(*value);
            }
        }
        // A limit SET below what the pending layout uses.
        if(D(e.detail)==D::Capacity && item && item->type==defs::kSystemTypeId) {
            return tr("The pending layout uses more than this");
        }
        if(D(e.detail)==D::Referenced && removed) {
            const auto why=removeBlocker(s,*removed);
            if(!why.isEmpty()) {return why;}
        }
    }
    return errorText(e);
}

QHash<int,QByteArray> LayoutTree::roleNames() const {
    return {{Key,"key"},{IsLoop,"isLoop"},{Depth,"depth"},{Label,"label"},{TypeName,"typeName"},
            {LoopId,"loopId"},{Health,"health"},{HealthText,"healthText"},{Pending,"pending"},
            {RateHz,"rateHz"},{Realtime,"realtime"},{Budget,"budget"},{HasBudget,"hasBudget"}};
}
QVariant LayoutTree::data(const QModelIndex &i,int role) const {
    if(!i.isValid() || i.row()<0 || size_t(i.row())>=m_rows.size()) {return {};}
    const auto &r=m_rows[i.row()];
    switch(role) {
    case Key:return r.key;case IsLoop:return r.isLoop;case Depth:return r.depth;
    case Label:case Qt::DisplayRole:return r.label;case TypeName:return r.type;case LoopId:return r.loop;
    case Health:return r.state;case HealthText:return r.health;case Pending:return r.pending;
    case RateHz:return r.rate;case Realtime:return r.realtime;
    case Budget:return m_budgets.value(r.loop,0.0);
    case HasBudget:return r.isLoop && m_budgets.contains(r.loop);
    default:return {};
    }
}
QStringList LayoutTree::keys() const {
    QStringList result;for(const auto &r:m_rows) {result<<r.key;}return result;
}
void LayoutTree::setBudgets(const QHash<int,double> &budgets) {
    if(budgets==m_budgets) {return;}
    m_budgets=budgets;
    if(!m_rows.empty()) {emit dataChanged(index(0),index(int(m_rows.size())-1),{Budget,HasBudget});}
}
namespace {
using InstanceKeys=std::set<InstanceKey>;
// The instances wired to each instance, within its loop.
std::map<InstanceKey,std::vector<InstanceKey>> wiredInstances(const DeviceSnapshot &s,const InstanceKeys &keys) {
    std::map<InstanceKey,std::vector<InstanceKey>> wiredBy;
    for(const auto &k:keys) {
        if(k.first==defs::kLoopTypeId) {continue;}
        const auto *e=anyEntry(s,k);const auto *t=typeOf(s,k.first);if(!t) {continue;}
        for(const auto &[id,v]:e->params) {
            const auto it=t->items.find(id);if(it==t->items.end() || !isWiring(it->second.descriptor)) {continue;}
            const auto bits=valueBits(v);if(!bits || !defs::isWiringRef(bits)) {continue;}
            const InstanceKey target{defs::wiringRefType(bits),defs::wiringRefInstance(bits)};
            const auto *te=anyEntry(s,target);
            if(target!=k && te && te->instance.loop==e->instance.loop) {wiredBy[target].push_back(k);}
        }
    }
    return wiredBy;
}
// Parent of a module: an instance in its loop wired to it that is not
// itself wired to by another instance (one level, never a cycle).
std::map<InstanceKey,InstanceKey> treeParents(const DeviceSnapshot &s,const InstanceKeys &keys) {
    const auto wiredBy=wiredInstances(s,keys);
    std::map<InstanceKey,InstanceKey> parent;
    for(const auto &[target,users]:wiredBy) {
        for(const auto &u:users) {
            if(!wiredBy.contains(u)) {parent.emplace(target,u);break;}
        }
    }
    return parent;
}
LayoutTreeRow treeRow(const DeviceSnapshot &s,InstanceKey k,int depth) {
    const auto *e=anyEntry(s,k);const auto *c=configuredEntry(s,k);
    LayoutTreeRow r;r.key=nodeKey(k.first,k.second);r.label=label(*e);r.type=typeName(s,k.first);
    r.loop=k.first==defs::kLoopTypeId?k.second:e->instance.loop;
    r.state=c?c->instance.state:0xFF;r.health=healthText(r.state);r.pending=pendingState(s,k);
    r.depth=depth;r.isLoop=k.first==defs::kLoopTypeId;
    if(r.isLoop) {r.rate=loopRate(*e);r.realtime=loopRealtime(c?*c:*e);}
    return r;
}
std::vector<LayoutTreeRow> treeRows(const DeviceSnapshot &s) {
    InstanceKeys keys;
    for(const auto &[k,e]:s.configured) {keys.insert(k);}
    for(const auto &[k,e]:s.pending) {keys.insert(k);}
    const auto parent=treeParents(s,keys);
    std::vector<LayoutTreeRow> rows;InstanceKeys placed;
    const auto modules=[&](uint8_t loop) {
        for(const auto &k:keys) {
            if(k.first==defs::kLoopTypeId || parent.contains(k) || anyEntry(s,k)->instance.loop!=loop) {continue;}
            rows.push_back(treeRow(s,k,1));placed.insert(k);
            for(const auto &[child,p]:parent) {if(p==k) {rows.push_back(treeRow(s,child,2));placed.insert(child);}}
        }
    };
    for(const auto &k:keys) {
        if(k.first!=defs::kLoopTypeId) {continue;}
        rows.push_back(treeRow(s,k,0));modules(k.second);
    }
    // Instances whose loop is not in the layout (or whose parent was not
    // placed) still appear, unindented.
    for(const auto &k:keys) {
        if(k.first!=defs::kLoopTypeId && !placed.contains(k)) {rows.push_back(treeRow(s,k,0));}
    }
    return rows;
}
} // namespace
void LayoutTree::reset(const std::shared_ptr<const DeviceSnapshot> &snapshot) {
    beginResetModel();m_rows.clear();
    if(snapshot) {m_rows=treeRows(*snapshot);}
    endResetModel();
}

QHash<int,QByteArray> ParamTable::roleNames() const {
    return {{Key,"key"},{Name,"name"},{Group,"group"},{Unit,"unit"},{Description,"description"},
            {Editor,"editor"},{ValueText,"valueText"},{PendingText,"pendingText"},{IsPending,"isPending"},
            {Unsaved,"unsaved"},{Locked,"locked"},{ReadOnly,"readOnly"},{RebootRequired,"rebootRequired"},
            {RangeText,"rangeText"},{Enums,"enums"},{ValueBits,"valueBits"},{EditState,"editState"},
            {EditNote,"editNote"},{EditText,"editText"},{Minimum,"minimum"},{Maximum,"maximum"},
            {ValueType,"valueType"},{SafeNote,"safeNote"},{GroupStart,"groupStart"},{PinName,"pinName"},{Drive,"drive"}};
}
QVariant ParamTable::data(const QModelIndex &i,int role) const {
    if(!i.isValid() || i.row()<0 || size_t(i.row())>=m_rows.size()) {return {};}
    const auto &r=m_rows[i.row()];
    switch(role) {
    case Key:return r.key;case Name:case Qt::DisplayRole:return r.name;case Group:return r.group;
    case Unit:return r.unit;case Description:return r.description;case Editor:return r.editor;
    case ValueText:return r.value;case PendingText:return r.pendingValue;case IsPending:return r.pending;
    case Unsaved:return r.unsaved;case Locked:return r.locked;case ReadOnly:return r.readOnly;
    case RebootRequired:return r.reboot;case RangeText:return r.range;case Enums:return r.enums;
    case ValueBits:return QVariant::fromValue(r.bits);case EditState:return r.editState;
    case EditNote:return r.editNote;case EditText:return r.editText;
    case Minimum:return r.minimum;case Maximum:return r.maximum;case ValueType:return r.valueType;
    case SafeNote:return r.safeNote;
    case PinName:return r.pinName;
    case Drive:return r.drive;
    // The first row of a named group: the card prints the heading there.
    case GroupStart:return !r.group.isEmpty() && (i.row()==0 || m_rows[i.row()-1].group!=r.group);
    default:return {};
    }
}
ParamTable::Row ParamTable::describe(const ModelItem &item,const QString &key) {
    const auto &d=item.descriptor;
    Row r;r.key=key;r.name=str(d.name);
    const auto dot=d.name.find('.');r.group=dot==std::string::npos?QString():str(d.name.substr(0,dot));
    r.unit=str(d.unit);r.description=str(d.description);r.range=rangeText(item);
    r.valueType=int(d.value_type);
    r.editor=d.value_type==ValueType::Bool?"bool":d.value_type==ValueType::Enum?"enum":isGpio(d)?"gpio":"number";
    for(const auto &e:item.enums) {r.enums<<QVariantMap{{"value",e.value},{"name",str(e.name)}};}
    if(d.has_min) {r.minimum=formatValue(item,d.min_bits);}
    if(d.has_max) {r.maximum=formatValue(item,d.max_bits);}
    r.reboot=flag(d,defs::ItemFlag::RebootRequired);
    r.readOnly=flag(d,defs::ItemFlag::ReadOnly);
    return r;
}
// Rows grouped by name prefix: ungrouped names first (G4 "General"), then the
// groups in order of first appearance.
void ParamTable::groupRows(std::vector<Row> &rows) {
    QStringList groups;
    for(const auto &r:rows) {if(!groups.contains(r.group)) {groups<<r.group;}}
    const auto rank=[&](const QString &g) {return g.isEmpty()?-1:int(groups.indexOf(g));};
    std::stable_sort(rows.begin(),rows.end(),[&](const Row &a,const Row &b) {return rank(a.group)<rank(b.group);});
}
void ParamTable::reset(const std::shared_ptr<const DeviceSnapshot> &snapshot,std::optional<InstanceKey> node,bool armed,
                       const QHash<QString,ParamEdit> &edits,const QSet<QString> &changed,int filter,const QString &text,
                       const DriveRows &drives) {
    std::vector<Row> next;m_total=m_changed=m_pending=m_unsaved=0;
    if(snapshot && node) {
        const auto &s=*snapshot;
        const auto *c=configuredEntry(s,*node);const auto *p=pendingEntry(s,*node);
        const auto *t=typeOf(s,node->first);
        if(t && (c || p)) {
            const auto rowOf=[&](uint16_t id,const ModelItem &item) {
                const auto &d=item.descriptor;
                Row r=describe(item,itemKey(node->first,node->second,id));
                r.readOnly=r.readOnly || !p; // a removed instance is not edited
                r.locked=armed && flag(d,defs::ItemFlag::LockedWhileArmed);
                const auto current=paramBits(c,id),staged=paramBits(p,id);
                if(c) {
                    r.bits=current.value_or(0);r.value=current?formatValue(item,*current):QString();
                    r.pending=staged && current && *staged!=*current;
                    if(r.pending) {r.pendingValue=formatValue(item,*staged);r.bits=*staged;}
                } else {
                    // A pending-only instance: every param is staged.
                    r.bits=staged.value_or(d.default_bits);r.value=formatValue(item,r.bits);r.pending=true;
                    r.pendingValue=r.value;
                }
                annotate(r,d,s.info,edits,changed);
                return r;
            };
            std::set<uint16_t> beside;
            for(const auto &[pin,drive]:drives.beside) {beside.insert(drive);}
            for(const auto &[id,item]:t->items) {
                const auto &d=item.descriptor;
                if(d.kind!=ItemKind::Param || isWiring(d) || d.isSource() || beside.contains(id) || drives.hidden.contains(id)) {continue;}
                Row r=rowOf(id,item);
                bool pending=r.pending,unsaved=r.unsaved;auto names=r.name;
                const auto drive=drives.beside.find(id);
                if(const auto it=drive==drives.beside.end()?t->items.end():t->items.find(drive->second);it!=t->items.end()) {
                    const auto v=rowOf(it->first,it->second);
                    r.drive={{"key",v.key},{"name",v.name},{"valueText",v.value},{"pendingText",v.pendingValue},{"isPending",v.pending},
                             {"valueBits",QVariant::fromValue(v.bits)},{"enums",v.enums},{"locked",v.locked},{"readOnly",v.readOnly},
                             {"unsaved",v.unsaved},{"editState",v.editState},{"editNote",v.editNote}};
                    pending=pending || v.pending;unsaved=unsaved || v.unsaved;names+=' '+v.name;
                }
                // One row each, not a group per role.
                if(drives.roles.contains(id)) {r.group.clear();}
                count(pending,unsaved);
                if(filter==1 && !(pending || unsaved)) {continue;}
                if(filter==2 && !pending) {continue;}
                if(!text.isEmpty() && !names.contains(text,Qt::CaseInsensitive)) {continue;}
                next.push_back(std::move(r));
            }
            groupRows(next);
        }
    }
    publish(std::move(next));
}
void ParamTable::annotate(Row &r,const ItemDescriptor &d,const DeviceInfo &info,const QHash<QString,ParamEdit> &edits,
                          const QSet<QString> &changed) {
    if(isGpio(d)) {r.pinName=boardPinName(info,r.bits);}
    r.unsaved=changed.contains(r.key);
    if(const auto it=edits.find(r.key);it!=edits.end()) {
        r.editState=it->state;r.editNote=it->note;r.editText=it->text;
    }
}
void ParamTable::count(bool pending,bool unsaved) {
    ++m_total;
    if(pending) {++m_pending;}
    if(unsaved) {++m_unsaved;}
    if(pending || unsaved) {++m_changed;}
}
void ParamTable::resetSystem(const std::shared_ptr<const DeviceSnapshot> &snapshot,bool armed,const QHash<QString,ParamEdit> &edits,
                             const QSet<QString> &changed,bool safeMode,bool pendingReboot) {
    std::vector<Row> next;m_total=m_changed=m_pending=m_unsaved=0;
    if(snapshot) {
        const auto &s=*snapshot;
        if(const auto *t=typeOf(s,defs::kSystemTypeId)) {
            for(const auto &[id,item]:t->items) {
                const auto &d=item.descriptor;
                const auto running=paramBitsOf(s.system_params,id);
                if(d.kind!=ItemKind::Param || flag(d,defs::ItemFlag::ReadOnly) || !running) {continue;}
                // A board with no UART link has no link settings to offer (multi_controller/D-169).
                if(d.name.starts_with("link.") && !uartLinkOffered(s.info)) {continue;}
                Row r=describe(item,itemKey(defs::kSystemTypeId,0,id));
                r.locked=armed && (r.reboot || flag(d,defs::ItemFlag::LockedWhileArmed));
                // Only a reboot param has a pending value; a live one is the running one.
                const auto saved=r.reboot?paramBitsOf(s.pending_system_params,id).value_or(*running):*running;
                r.bits=*running;r.value=formatValue(item,*running);
                if(saved!=*running) {
                    const auto savedText=formatValue(item,saved);
                    r.bits=saved;
                    // Defaults run; the saved value comes back at a normal boot.
                    if(safeMode) {r.safeNote=tr("Safe mode runs %1 · %2 after a normal boot").arg(r.value,savedText);}
                    if(safeMode && !pendingReboot) {r.value=savedText;}
                    else {r.pending=true;r.pendingValue=savedText;}
                }
                annotate(r,d,s.info,edits,changed);
                count(r.pending,r.unsaved);
                next.push_back(std::move(r));
            }
            groupRows(next);
        }
    }
    publish(std::move(next));
}
int ParamTable::attentionCount() const {
    return int(std::count_if(m_rows.begin(),m_rows.end(),[](const Row &r) {
        return r.editState=="rejected" || r.editState=="uncertain" || r.editState=="clamped";
    }));
}
int ParamTable::columnBreak() const {
    // A row takes 40 px and a group heading about 30.
    constexpr int kRow=4,kHeading=3;
    std::vector<std::pair<int,int>> starts; // each later group's first row, and the height above it
    int height=0;
    for(size_t i=0;i<m_rows.size();++i) {
        if(i && m_rows[i].group!=m_rows[i-1].group) {starts.emplace_back(int(i),height);}
        if(!m_rows[i].group.isEmpty() && (!i || m_rows[i].group!=m_rows[i-1].group)) {height+=kHeading;}
        height+=kRow;
    }
    int best=int(m_rows.size()),tallest=height;
    for(const auto &[row,above]:starts) {
        if(const auto taller=std::max(above,height-above);taller<tallest) {best=row;tallest=taller;}
    }
    return best;
}
void ParamTable::publish(std::vector<Row> next) {
    // The same rows update in place, so an editor keeps its focus and text
    // while a value is sent and read back; other changes reset the model.
    const bool same=next.size()==m_rows.size() &&
        std::equal(next.begin(),next.end(),m_rows.begin(),[](const Row &a,const Row &b) {return a.key==b.key;});
    if(same) {
        m_rows=std::move(next);
        if(!m_rows.empty()) {emit dataChanged(index(0),index(int(m_rows.size())-1));}
        return;
    }
    beginResetModel();m_rows=std::move(next);endResetModel();
}
} // namespace drivelink::gui
