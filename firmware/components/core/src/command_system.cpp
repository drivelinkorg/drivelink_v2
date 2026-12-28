// The System commands of CommandService, with GET_INFO and the task statistics.
#include "core/command_service.hpp"
#include "command_helpers.hpp"
#include "core_os/clock.hpp"
#include "core_os/system_diagnostics.hpp"
#include "drivelink/protocol/gen/type_loop.hpp"

namespace core {
Status CommandService::getTaskStats(wire::Writer &w)
{
    namespace p = drivelink::protocol;
    std::array<p::TaskStats, p::kMaxTaskStats> rows{};
    size_t count = core_os::fixedTaskStats(rows);
    for (size_t i = 0; i < m_core.loopCapacity() && count < rows.size(); ++i) {
        const auto *loop = m_core.loopAt(i);
        if (!loop) { continue; }
        const auto id = loop->id();
        rows[count++] = {p::TaskKind::Loop, id, m_core.loopStackHighWater(id), m_core.loopPlacement(id)};
    }
    w.appendU8(static_cast<uint8_t>(count));
    for (size_t i = 0; i < count; ++i) { p::writeTaskStats(w, rows[i]); }
    p::writeHeapStats(w, core_os::heapStats());
    return {};
}

Status CommandService::getInfo(wire::Writer &w)
{
    prepareDescriptors();
    w.appendU8(cw::kVersion);cw::string(w,m_info.version);cw::string(w,m_info.build_id);
    w.appendU32Le(m_descriptor_hash);w.appendU32Le(static_cast<uint32_t>(m_core.capture().capacityBytes()));
    w.appendU16Le(m_info.max_payload);w.appendU8(static_cast<uint8_t>(m_core.instanceCount()));
    w.appendU8((m_core.pendingReboot()?1:0)|(m_core.layoutInvalid()?2:0)|
        (m_core.configLoadedFromNvs()?4:0)|(m_core.safeMode()?8:0));
    w.appendU8(static_cast<uint8_t>(m_core.loopCount()));
    for (size_t i=0;i<m_core.loopCapacity();++i) {
        const auto *l=m_core.loopAt(i); if (!l) { continue; }
        const Ref rate{defs::kLoopTypeId,l->id(),defs::loop::kRateHz};uint32_t hz=0;
        const auto st=m_core.params().get({&rate,1},{&hz,1});if(!st.ok()) { return st; }
        w.appendU8(l->id());cw::string(w,l->name());w.appendU32Le(hz);
        w.appendU8(l->realtime()?1:0);
    }
    if (!drivelink::protocol::writeDeviceId(w, m_info.device_id)) { return bad(Detail::BufferTooSmall); }
    (void)drivelink::protocol::writeDeviceName(w, m_core.name());
    w.appendU32Le(m_core.linkTrialRemainingMs(core_os::nowUs()));
    const auto &board = m_core.board();
    drivelink::protocol::writePlatformIdentity(w, {
        static_cast<uint8_t>(board.mcu->kind), board.mcu->cores,
        static_cast<uint16_t>(board.id), board.hash, static_cast<uint8_t>(m_core.linkTransport())});
    static_assert(drivelink::protocol::kClosedGroupMask == drivelink::hwcaps::pin_group::kAll);
    // The name is validated at build time and closedGroups() is at most kAll,
    // so only a full buffer can fail here.
    if (!drivelink::protocol::writeImageIdentity(w, m_info.image, m_core.closedGroups())) {
        return bad(Detail::BufferTooSmall);
    }
    return {};
}

Status CommandService::system(cw::Header h, wire::Reader &r, wire::Writer &w,
                              std::optional<uint32_t> received_generation)
{
    if (static_cast<defs::SystemOp>(h.op) == defs::SystemOp::SetName) {
        std::array<char, drivelink::protocol::kDeviceNameBytes + 1> name{};
        if (!drivelink::protocol::readDeviceName(r, name) || !r.done()) { return bad(Detail::BadValue); }
        return m_core.setName(name.data());
    }
    if (static_cast<defs::SystemOp>(h.op) == defs::SystemOp::BenchStall) {
        const auto loop = r.readU8(); const auto ms = r.readU16Le();
        if (!r.done() || !ms || ms > 10000) { return bad(); }
        if (!m_info.bench_crash) { return bad(Detail::Unsupported); }
        auto *target = m_core.findLoop(loop);
        if (!target) { return bad(Detail::LoopMismatch); }
        target->benchStall(static_cast<uint32_t>(ms) * 1000U); return {};
    }
    if (!r.done()) { return bad(); }
    switch (static_cast<defs::SystemOp>(h.op)) {
    case defs::SystemOp::GetTaskStats:return getTaskStats(w);
    case defs::SystemOp::GetCrashRecord:
        drivelink::protocol::writeCrashRecord(w, core_os::lastCrashRecord());
        return {};
    case defs::SystemOp::GetInfo:return getInfo(w);
    case defs::SystemOp::BenchCrash:
        if(!m_info.bench_crash) { return bad(Detail::Unsupported); }
        if(m_core.params().armed()) { return Status::fail(Result::Armed,Detail::LockedWhileArmed); }
        m_after=AfterReply::Crash;return {};
    case defs::SystemOp::Save:return m_core.save();
    case defs::SystemOp::Arm:return m_core.arm(m_origin,received_generation);
    case defs::SystemOp::Disarm:m_core.disarm();return {};
    case defs::SystemOp::AckFault:return m_core.acknowledgeFault(m_origin);
    case defs::SystemOp::Revert:return m_core.revert();
    case defs::SystemOp::FactoryReset: {
        auto st=m_core.factoryReset();if(st.ok()) { m_after=AfterReply::Reboot; } return st;
    }
    case defs::SystemOp::ExitSafeMode: {
        if(m_core.params().armed()) { return Status::fail(Result::Armed,Detail::LockedWhileArmed); }
        auto st=m_core.exitSafeMode();if(st.ok()) { m_after=AfterReply::Reboot; } return st;
    }
    case defs::SystemOp::Reboot:
        if(m_core.params().armed()) { return Status::fail(Result::Armed,Detail::LockedWhileArmed); }
        m_after=AfterReply::CommitAndReboot;return {};
    case defs::SystemOp::RebootToLoader:
        if (m_core.params().armed()) { return Status::fail(Result::Armed, Detail::LockedWhileArmed); }
        if (!m_info.rom_loader) { return bad(Detail::Unsupported); }
        m_after = AfterReply::RebootToLoader;
        return {};
    case defs::SystemOp::LinkConfirm:return m_core.confirmLink(core_os::nowUs());
    default:return bad(Detail::Unsupported);
    }
}
}
