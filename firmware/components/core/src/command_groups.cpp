// The Group commands of CommandService.
#include "core/command_service.hpp"
#include "command_helpers.hpp"

namespace core {
Status CommandService::listGroups(wire::Reader &r, wire::Writer &w)
{
    auto &groups = m_core.groups();
    const auto start = r.readU16Le();
    const auto subs = groups.capacity(GroupKind::Subscription);
    const auto cmds = groups.capacity(GroupKind::Command);
    const auto total = subs + cmds;
    if (!r.done() || start > total) { return bad(); }
    if (w.remaining() < 5) { return bad(Detail::BufferTooSmall); }
    page(w, static_cast<uint16_t>(total), cw::kEnd, 0);
    uint16_t next = start; uint8_t count = 0;
    // NOLINTNEXTLINE(bugprone-too-small-loop-variable): the total of two uint8_t counts
    for (; next < total; ++next) {
        const bool sub = next < subs;
        const auto kind = sub ? GroupKind::Subscription : GroupKind::Command;
        const auto id = static_cast<uint8_t>(sub ? next : next - subs);
        const auto &g = *groups.info(kind, id);
        if (w.remaining() < 8 + 4U * g.count) { break; }
        w.appendU8(sub ? 0 : 1); w.appendU8(id);
        w.appendU8((g.configured ? 1 : 0) | (g.enabled ? 2 : 0));
        w.appendU8(g.loop); w.appendU8(g.epoch); w.appendU16Le(g.divider); w.appendU8(g.count);
        for (size_t i = 0; i < g.count; ++i) {
            w.appendU8(g.refs[i].type); w.appendU8(g.refs[i].instance); w.appendU16Le(g.refs[i].id);
        }
        ++count;
    }
    return finishPage(w, total, next, count);
}

Status CommandService::group(cw::Header h, wire::Reader &r, wire::Writer &w)
{
    auto &groups = m_core.groups();
    const auto op = static_cast<defs::GroupOp>(h.op);
    if (op == defs::GroupOp::List) { return listGroups(r, w); }
    const auto id = r.readU8();
    const auto kind = op == defs::GroupOp::CmdConfig || op == defs::GroupOp::CmdClear ?
        GroupKind::Command : GroupKind::Subscription;
    if (w.remaining() < 2) { return bad(Detail::BufferTooSmall); }
    Status st;
    switch (op) {
    case defs::GroupOp::SubConfig:
    case defs::GroupOp::CmdConfig: {
        const auto loop = r.readU8();
        const uint16_t divider = kind == GroupKind::Subscription ? r.readU16Le() : 1;
        const auto count = r.readU8();
        if (!r.ok() || count > kMaxGroupEntries || r.remaining() != size_t{4} * count) { return bad(); }
        for (size_t i = 0; i < count; ++i) { m_refs[i] = ref(r); }
        st = groups.configure(kind, id, loop, divider, {m_refs.data(), count}, m_core.params().armed());
        break;
    }
    case defs::GroupOp::SubEnable: {
        const auto enabled = r.readU8();
        if (!r.done() || enabled > 1) { return bad(); }
        st = groups.enable(id, enabled != 0); break;
    }
    case defs::GroupOp::SubClear:
    case defs::GroupOp::CmdClear:
        if (!r.done()) { return bad(); }
        st = groups.clear(kind, id, m_core.params().armed(), m_origin); break;
    default: return bad(Detail::Unsupported);
    }
    if (st.ok()) {
        w.appendU8(groups.info(kind, id)->epoch);
        w.appendU8(static_cast<uint8_t>((kind == GroupKind::Subscription ? defs::kSubGroupChannelFirst :
            defs::kCmdGroupChannelFirst) + id));
    }
    return st;
}
}
