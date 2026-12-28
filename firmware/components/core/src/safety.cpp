#include "core/core.hpp"
#include "core_os/clock.hpp"
#include "core_os/diag_sink.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "staged_swap.hpp"

namespace core {
namespace codes = drivelink::protocol::defs::diag::codes::core;
namespace {
constexpr uint32_t kGateWaitUs = 10000;
Status raced() { return Status::fail(Result::Busy, Detail::DisarmRaced); }
}

// While disarmed, the monitor closes the stop gate for a few microseconds every
// 10 ms. That is no reason to refuse a command (issue 434): wait and attempt it
// again. `generation` stays the same across the attempts, so a disarm at any
// point, during the wait too, cancels the command for good.
template <typename Attempt>
Status Core::pastStopGate(uint32_t generation, Attempt &&attempt) {
    std::optional<Status> result;
    (void)detail::boundedWait([&] {
        // Sample the ticket first. A disarm after the generation check still
        // invalidates this ticket before the disarm completes.
        const auto ticket = m_arm.ticket();
        result = generation == m_arm.disarmGeneration() ? attempt(ticket) : raced();
        return result.has_value();
    }, m_gate_wait, kGateWaitUs, m_config.stop_gate_sleeps);
    return result.value_or(raced()); // still closed: a stop that has not finished
}

Status Core::arm(const ConnectionGuard &origin, std::optional<uint32_t> received_generation) {
    return pastStopGate(received_generation.value_or(m_arm.disarmGeneration()),
                        [&](uint32_t ticket) { return tryArm(origin, ticket); });
}

std::optional<Status> Core::tryArm(const ConnectionGuard &origin, uint32_t ticket) {
    if (ticket & ArmState::kFault) { return Status::fail(Result::Fault, Detail::FaultLatched); }
    if (!m_running) { return Status::fail(Result::Busy, Detail::NotAtBoot); }
    if (ticket & ArmState::kStopping) { return std::nullopt; }
    if (m_safe_mode) { return Status::fail(Result::Fault, Detail::SafeMode); }
    if (m_layout_invalid) { return Status::fail(Result::Fault, Detail::LayoutInvalid); }
    if (m_link.trialActive()) { return Status::fail(Result::Busy, Detail::LinkTrialActive); }
    if (pendingReboot()) { return Status::fail(Result::Fault, Detail::RebootPending); }
    if (m_ota.blocksArm()) { return Status::fail(Result::Busy,m_ota.pending() ? Detail::OtaPendingConfirm : Detail::OtaActive); }
    if (m_aux_update.active()) { return Status::fail(Result::Busy, Detail::AuxUpdateActive); }
    if (instancesFailed()) { return Status::fail(Result::Fault, Detail::StartFailed); }
    if (core_os::diagBlocksArm()) { return Status::fail(Result::Fault, Detail::BlocksArm); }
    bool configured = false;
    for (size_t i = 0; i < m_groups.capacity(GroupKind::Command); ++i) {
        configured |= m_groups.info(GroupKind::Command, static_cast<uint8_t>(i))->configured;
    }
    if (!configured) { return Status::fail(Result::InvalidArgument, Detail::NoCommandGroup); }
    // Last before the commit: a lost link disarms after closing (multi_controller/D-114).
    if (!origin.isOpen()) { return raced(); }
    // A changed ticket is the monitor's gate or a disarm. The next attempt
    // tells them apart: a disarm advances the generation before the ticket.
    const bool armed = (ticket & ArmState::kArmed) ? ticket == m_arm.ticket() : m_arm.commit(ticket, core_os::nowUs());
    return armed ? std::optional(Status::success()) : std::nullopt;
}

Status Core::acknowledgeFault(const ConnectionGuard &origin) {
    // A fault that latches from here on is a new one, which this ACK must keep.
    return pastStopGate(m_arm.disarmGeneration(), [&](uint32_t ticket) -> std::optional<Status> {
        if (ticket & ArmState::kArmed) { return Status::fail(Result::Armed, Detail::LockedWhileArmed); }
        if (ticket & ArmState::kStopping) { return std::nullopt; }
        if (core_os::diagDisarmsActive()) { return Status::fail(Result::Fault, Detail::FaultActive); }
        if (!origin.isOpen()) { return raced(); }
        return m_arm.acknowledge(ticket) ? std::optional(Status::success()) : std::nullopt;
    });
}

void Core::monitor(int64_t now) {
    uint32_t word = 0; int64_t armed_at = 0;
    if (!m_arm.snapshot(word, armed_at)) { return; }
    const bool armed = (word & ArmState::kArmed) && !(word & (ArmState::kFault | ArmState::kStopping));
    bool stalled = false, stop_claimed = false;
    for (size_t i = 0; i < m_config.max_loops; ++i) {
        auto *loop = m_loops[i]; if (!loop) { continue; }
        auto &hb = m_heartbeats[i];
        const auto value = loop->heartbeat();
        if (value != hb.value) {
            hb.value = value; hb.advanced_us = now;
            if (hb.stalled) { core_os::clearDiag(codes::kLoopStalled, loop->id()); hb.stalled = false; }
        }
        if (armed && now - hb.advanced_us > static_cast<int64_t>(3U * loop->periodUs() + 5000U)) {
            // Publish the stopping gate before raising: a re-arm cannot
            // release the force while this callback is applying it.
            if (!stop_claimed) {
                if (!m_arm.claimStop(word)) { return; } // a disarm/re-arm invalidated this observation
                stop_claimed = true;
            }
            core_os::raiseDiag(codes::kLoopStalled, loop->id());
            hb.stalled = true; stalled = true;
        }
    }
    bool expired = false;
    if (armed && !stalled) {
        int64_t latest = armed_at; bool available = true;
        for (size_t i = 0; i < m_groups.capacity(GroupKind::Command); ++i) {
            int64_t received = 0;
            if (!m_groups.lastCommandUs(static_cast<uint8_t>(i), received)) { available = false; continue; }
            if (received > latest) { latest = received; }
        }
        // A contended nonblocking read is unknown, never proof of timeout.
        expired = available && now - latest >= m_watchdog_us.load(std::memory_order_relaxed);
        if (expired) {
            if (!m_arm.claimStop(word)) { return; }
            stop_claimed = true;
            core_os::raiseDiag(codes::kWatchdogTimeout);
            core_os::clearDiag(codes::kWatchdogTimeout);
        }
    }
    const auto after = m_arm.ticket();
    if (!stop_claimed && !(after & ArmState::kArmed)) {
        // Repeat while disarmed: even a stale transition hook on another
        // core cannot leave a released force after that loop stops running.
        stop_claimed = m_arm.claimStop(after);
    }
    if (stop_claimed) {
        for (size_t i = 0; i < m_emergency_count; ++i) { m_emergency[i]->emergencyStop(); }
        m_arm.word.fetch_and(~ArmState::kStopping, std::memory_order_release);
    }
}
} // namespace core
