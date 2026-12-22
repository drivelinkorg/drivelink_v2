#pragma once

/// Core family AuxUpdate (docs/protocol/aux-update.md): takes an aux
/// controller's firmware image from the host and hands it to the instance
/// whose aux it is for. The instance does the work in its loop
/// (`core/aux_update.hpp`); nothing here waits for it.
///
/// Threads: the config caller owns everything; `active()` may be read from
/// any task.

#include <memory>
#include <span>

#include "core/aux_update.hpp"
#include "core/status.hpp"

namespace core {

class Core;

class AuxUpdateService {
public:
    using Begin = AuxUpdateJob::Begin;
    using Kind = AuxUpdateJob::Kind;
    using Progress = AuxUpdateJob::Status;
    using WriteAck = drivelink::protocol::aux_update::WriteAck;

    explicit AuxUpdateService(Core &core) : m_core(core) {}

    /// Once at boot, after the instances run: allocates the buffer if one of
    /// them can update its aux (its module type's `shared_ram_bytes` counts it).
    void initialize();

    /// Start updating `begin.node`'s aux, or recovering its bootloader. Ok
    /// also for the job already under way.
    Status begin(Kind kind, const Begin &begin);
    /// The bytes are taken in order. `ack` is set whenever an update has the
    /// buffer, on a refusal too.
    Status write(uint32_t offset, std::span<const uint8_t> bytes, WriteAck &ack);
    /// Every byte is written: verify and start the new image.
    Status finish();
    /// Stop the update; it is over once `progress()` isn't active. Forgets one that ended.
    Status abort();
    Progress progress() const { return m_job ? m_job->status() : Progress{}; }

    /// An update is under way: ARM and firmware updates of this device are refused.
    bool active() const { return m_job && m_job->active(); }

private:
    Status disarmed() const;
    /// The running instance `node` names, if it can update its aux.
    Status find(drivelink::protocol::aux_update::NodeRef node, AuxUpdateNode *&out) const;

    Core &m_core;
    std::unique_ptr<AuxUpdateJob> m_job; ///< set at boot, never after
};

} // namespace core
