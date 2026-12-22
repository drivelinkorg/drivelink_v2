#include "core/aux_update_service.hpp"

#include "core/core.hpp"

namespace core {

namespace {

AuxUpdateNode *updateNode(const detail::InstanceRecord *record)
{
    if (record == nullptr || record->state != InstanceState::Running || !record->object) {
        return nullptr;
    }
    return static_cast<AuxUpdateNode *>(record->object->queryInterface(kAuxUpdateInterface));
}

} // namespace

void AuxUpdateService::initialize()
{
    for (size_t i = 0; i < m_core.configuredCount() && !m_job; ++i) {
        if (updateNode(m_core.recordAt(i)) != nullptr) {
            m_job = std::make_unique<AuxUpdateJob>();
        }
    }
}

Status AuxUpdateService::disarmed() const
{
    return m_core.params().armed() ? Status::fail(Result::Armed, Detail::LockedWhileArmed) : Status::success();
}

Status AuxUpdateService::find(drivelink::protocol::aux_update::NodeRef node, AuxUpdateNode *&out) const
{
    const detail::InstanceRecord *record = m_core.findRecord(node.type, node.instance);
    if (record == nullptr) {
        return Status::fail(Result::NotFound, Detail::UnknownRef);
    }
    if (record->state != InstanceState::Running) {
        return Status::fail(Result::Fault, m_core.safeMode() ? Detail::SafeMode : Detail::StartFailed);
    }
    out = updateNode(record);
    return out != nullptr ? Status::success() : Status::fail(Result::InvalidArgument, Detail::Unsupported);
}

Status AuxUpdateService::begin(Kind kind, const Begin &begin)
{
    if (const Status st = disarmed(); !st.ok()) {
        return st;
    }
    AuxUpdateNode *node = nullptr;
    if (const Status st = find(begin.node, node); !st.ok()) {
        return st;
    }
    if (m_core.ota().transaction()) {
        return Status::fail(Result::Busy, Detail::OtaActive);
    }
    if (active()) {
        return kind == m_job->kind() && begin == m_job->begin() && !m_job->abortRequested()
                   ? Status::success()
                   : Status::fail(Result::Busy, Detail::AuxUpdateActive);
    }
    if (!m_job || !m_core.isRunning()) {
        return Status::fail(Result::Busy, Detail::NotAtBoot);
    }
    switch (node->auxUpdateFit(kind, begin)) {
    case AuxUpdateFit::Ok:
        break;
    case AuxUpdateFit::Image:
        return Status::fail(Result::InvalidArgument, Detail::AuxUpdateImage);
    case AuxUpdateFit::Wiring:
        return Status::fail(Result::InvalidArgument, Detail::AuxRecoveryWiring);
    }
    m_job->reset(begin, kind); // active from here on: ARM is refused before the loop sees it
    node->startAuxUpdate(*m_job);
    return Status::success();
}

Status AuxUpdateService::write(uint32_t offset, std::span<const uint8_t> bytes, WriteAck &ack)
{
    if (const Status st = disarmed(); !st.ok()) {
        return st;
    }
    if (!m_job || m_job->state() != AuxUpdateJob::State::Receiving || m_job->abortRequested()) {
        return Status::fail(Result::InvalidArgument, Detail::WrongState);
    }
    if (bytes.empty() || bytes.size() > drivelink::protocol::aux_update::kChunkBytes) {
        return Status::fail(Result::InvalidArgument, Detail::BadValue);
    }
    const uint32_t next = m_job->accepted();
    const auto count = static_cast<uint32_t>(bytes.size());
    ack = {next, static_cast<uint16_t>(m_job->freeBytes())};
    if (offset < next && count <= next - offset) {
        return Status::success(); // sent again: the SHA-256 covers what was taken
    }
    if (offset != next || count > m_job->begin().size - next) {
        return Status::fail(Result::InvalidArgument, Detail::AuxUpdateOffset);
    }
    if (count > ack.free) {
        return Status::fail(Result::Busy, Detail::AuxUpdateFull);
    }
    m_job->append(bytes);
    ack = {next + count, static_cast<uint16_t>(ack.free - count)};
    return Status::success();
}

Status AuxUpdateService::finish()
{
    using State = AuxUpdateJob::State;
    if (const Status st = disarmed(); !st.ok()) {
        return st;
    }
    const State state = m_job ? m_job->state() : State::Idle;
    if (state == State::Verifying || state == State::Starting || state == State::Done) {
        return Status::success(); // asked again
    }
    if (state != State::Receiving || m_job->accepted() != m_job->begin().size || m_job->abortRequested()) {
        return Status::fail(Result::InvalidArgument, Detail::WrongState);
    }
    m_job->requestFinish();
    return Status::success();
}

Status AuxUpdateService::abort()
{
    if (const Status st = disarmed(); !st.ok()) {
        return st;
    }
    if (active()) {
        m_job->requestAbort();
    } else if (m_job) {
        m_job->clear();
    }
    return Status::success();
}

} // namespace core
