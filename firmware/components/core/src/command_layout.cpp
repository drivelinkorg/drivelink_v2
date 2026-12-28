// The Layout and Param commands of CommandService.
#include "core/command_service.hpp"
#include "command_helpers.hpp"
#include <cstring>

namespace core {
namespace {
bool label(wire::Reader &r, char (&s)[kLabelBytes+1]) {
    const auto n=r.readU8();
    if (!n || n>kLabelBytes || r.remaining()!=n) { return false; }
    for (size_t i=0;i<n;++i) { s[i]=static_cast<char>(r.readU8()); if (!s[i]) { return false; } }
    s[n]=0; return r.done();
}
}

Status CommandService::listInstances(wire::Reader &r, wire::Writer &w)
{
    const auto view=r.readU8();const auto start=r.readU16Le();
    if(!r.done() || view>1) { return bad(); }
    const bool pending=view && m_core.pendingLayout().active();
    const size_t total=pending ? m_core.pendingLayout().entries().size() : m_core.configuredCount();
    if(start>total) { return bad(); }
    page(w,static_cast<uint16_t>(total),cw::kEnd,0);
    uint16_t next=start;uint8_t count=0;
    for(;next<total && count<255;++next) {
        const detail::InstanceRecord *rec=nullptr;
        const PendingEntry *entry=nullptr;
        if(pending) { entry=&m_core.pendingLayout().entries()[next]; }
        else { rec=m_core.recordAt(next); }
        // recordAt is non-null below configuredCount(); the explicit
        // check keeps GCC -O3 (vdev's Release build) from assuming null.
        if(!entry && !rec) { break; }
        const char *name=entry ? entry->label : rec->label;
        if(w.remaining()<6+std::strlen(name)) { break; }
        w.appendU8(entry?entry->type_id:rec->type_id);w.appendU8(entry?entry->instance:rec->instance);
        w.appendU8(entry?entry->loop:rec->loop);
        w.appendU8(entry?0xFF:static_cast<uint8_t>(rec->state));cw::string(w,name);++count;
    }
    return finishPage(w, total, next, count);
}

Status CommandService::layout(cw::Header h, wire::Reader &r, wire::Writer &w)
{
    switch (static_cast<defs::LayoutOp>(h.op)) {
    case defs::LayoutOp::ListInstances:return listInstances(r,w);
    case defs::LayoutOp::AddInstance: {
        const auto type=r.readU8();auto loop=r.readU8();char name[kLabelBytes+1]{};
        if(!label(r,name)) { return bad(Detail::BadLabel); }
        const auto *t=m_core.registry().find(type);
        if(!t) { return bad(Detail::UnknownType); }
        if(w.remaining()<1) { return bad(Detail::BufferTooSmall); }
        uint8_t instance=0;auto st=m_core.addInstance(type,loop,name,instance);
        if(st.accepted()) { w.appendU8(instance); } return st;
    }
    case defs::LayoutOp::RemoveInstance: {
        const auto type=r.readU8(),instance=r.readU8();if(!r.done()) { return bad(); }
        return m_core.removeInstance(type,instance);
    }
    case defs::LayoutOp::SetLabel: {
        const auto type=r.readU8(),instance=r.readU8();char name[kLabelBytes+1]{};
        if(!label(r,name)) { return bad(Detail::BadLabel); }return m_core.setLabel(type,instance,name);
    }
    case defs::LayoutOp::DiscardPending:if(!r.done()) { return bad(); }return m_core.discardPending();
    default:return bad(Detail::Unsupported);
    }
}

Status CommandService::param(cw::Header h, wire::Reader &r, wire::Writer &w)
{
    const auto n=r.readU8();const bool set=h.op==static_cast<uint8_t>(defs::ParamOp::Set);
    if(h.op<1 || h.op>3 || !r.ok() || n>kMaxBatchEntries || r.remaining()!=size_t{n}*(set?8U:4U)) { return bad(); }
    if (set && m_core.ota().transaction()) { return Status::fail(Result::Busy,Detail::OtaActive); }
    if(w.remaining()<1+4U*n) { return bad(Detail::BufferTooSmall); }
    for(size_t i=0;i<n;++i) {
        m_refs[i]=ref(r);if(set) { m_sets[i]={m_refs[i],r.readU32Le()}; }
    }
    const auto refs=std::span(m_refs.data(),n);auto values=std::span(m_values.data(),n);
    Status st=set?m_core.params().set({m_sets.data(),n},values,m_origin):
        (h.op==3?m_core.getPending(refs,values):m_core.params().get(refs,values));
    if(st.accepted()) { w.appendU8(n);for(auto v:values) { w.appendU32Le(v); } }return st;
}
}
