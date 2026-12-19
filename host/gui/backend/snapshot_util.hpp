#pragma once
// Lookups into a DeviceSnapshot and the text helpers the backend's model and
// connection sources share. Internal to the backend: not part of its
// interface, and no rule lives here.
#include <drivelink/model.hpp>
#include <drivelink/protocol/defs.hpp>
#include <QCoreApplication>
#include <QLocale>
#include <algorithm>
#include <cmath>

namespace drivelink::gui::util {
// Text in the shared "DriveLink" translation context.
inline QString tr(const char *text) {return QCoreApplication::translate("DriveLink",text);}
inline QString str(const std::string &s) {return QString::fromStdString(s);}
inline bool flag(const ItemDescriptor &d,protocol::defs::ItemFlag f) {return (d.flags&uint16_t(f))!=0;}
// A type, or one of its items, from the snapshot's descriptors (nullptr when
// the device does not describe it).
inline const ModelType *typeOf(const DeviceSnapshot &s,uint8_t type) {
    const auto it=s.types.find(type);return it==s.types.end()?nullptr:&it->second;
}
inline const ModelItem *itemOf(const DeviceSnapshot &s,uint8_t type,uint16_t id) {
    const auto *t=typeOf(s,type);if(!t) {return nullptr;}
    const auto it=t->items.find(id);return it==t->items.end()?nullptr:&it->second;
}
inline const ModelItem *itemOf(const DeviceSnapshot &s,const Ref &r) {return itemOf(s,r.type,r.item);}
// The items a type describes (none when the device does not describe it).
inline const std::map<uint16_t,ModelItem> &itemsOf(const DeviceSnapshot &s,uint8_t type) {
    static const std::map<uint16_t,ModelItem> none;
    const auto *t=typeOf(s,type);return t?t->items:none;
}
// A type's signal by its full name, such as a source's `<name>.value`.
inline const ModelItem *signalNamed(const ModelType &type,const std::string &name) {
    for(const auto &[id,item]:type.items) {
        if(item.descriptor.kind==ItemKind::Signal && item.descriptor.name==name) {return &item;}
    }
    return nullptr;
}
// A param's value bits (nullopt without the param, or the instance).
inline std::optional<uint32_t> paramBitsOf(const std::map<uint16_t,Value> &params,uint16_t id) {
    const auto it=params.find(id);
    if(it==params.end()) {return std::nullopt;}
    return valueBits(it->second);
}
inline std::optional<uint32_t> paramBits(const ModelInstance *e,uint16_t id) {
    return e?paramBitsOf(e->params,id):std::nullopt;
}
// A loop the device reports as running (nullptr when it is not).
inline const LoopInfo *runningLoop(const DeviceSnapshot &s,uint8_t id) {
    const auto it=std::find_if(s.info.loops.begin(),s.info.loops.end(),[&](const LoopInfo &l){return l.id==id;});
    return it==s.info.loops.end()?nullptr:&*it;
}
// A typed number in the C locale: a leading '+' is allowed; nullopt for
// anything else that is not a finite number.
inline std::optional<double> parseNumber(QString text) {
    text=text.trimmed();
    if(text.startsWith('+')) {text.remove(0,1);}
    bool ok=false;const double value=QLocale::c().toDouble(text,&ok);
    if(!ok || !std::isfinite(value)) {return std::nullopt;}
    return value;
}
// The part of an item name before its first dot ("" when it has none).
inline QString prefixOf(const std::string &name) {
    const auto dot=name.find('.');
    return dot==std::string::npos?QString():str(name.substr(0,dot));
}
} // namespace drivelink::gui::util
