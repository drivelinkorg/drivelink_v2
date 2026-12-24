#include "mod_aux_link/update_driver.hpp"

#include <algorithm>
#include <array>

namespace mod_aux_link {

namespace link = drivelink::protocol::aux_link;

void UpdateDriver::start(core::AuxUpdateJob &job, hw::ResetLine *reset, int64_t now_us)
{
    *this = UpdateDriver{};
    m_job = &job;
    m_reset = reset;
    m_heard_us = now_us;
}

void UpdateDriver::startRecovered(core::AuxUpdateJob &job, int64_t now_us)
{
    start(job, nullptr, now_us);
    m_booting = m_recovered = true;
    awaitRestart(now_us);
}

// ---- Time ------------------------------------------------------------------------

void UpdateDriver::tick(int64_t now_us, uint32_t period_us)
{
    if (m_job == nullptr) {
        return;
    }
    if (m_pulse == Pulse::Held) {
        if (now_us - m_release_us < 0) {
            return;
        }
        (void)m_reset->hold(false);
        m_pulse = Pulse::Released;
        awaitRestart(now_us);
    }
    if (m_job->abortRequested() && m_step != Step::Leave && !m_leaving) {
        const bool in_bootloader = m_step == Step::Drives || m_step == Step::Survey || m_step == Step::Begin;
        if (m_acked || (!m_begun && !m_entered && !in_bootloader)) {
            end(State::Idle); // nothing left to start, or its app never stopped
            return;
        }
        if (in_bootloader && !m_begun) {
            m_step = Step::Leave;
            m_not_before_us = now_us;
        }
        // Else its app is on the way out, or UPDATE_BEGIN has no answer yet:
        // go on until the bootloader tells whether there is an app to start.
    }
    const int64_t least = m_begun ? kRestartUs : m_limit_us;
    const int64_t limit = std::max(least, kSilentTicks * static_cast<int64_t>(period_us));
    if (now_us - m_heard_us >= limit) {
        silent(now_us);
    }
}

void UpdateDriver::silent(int64_t now_us)
{
    if (m_job->abortRequested() || m_step == Step::Leave || m_leaving) {
        left();
    } else if (m_booting) {
        fail(Error::StartFailed);
    } else if (m_begun) {
        fail(Error::LinkLost);
    } else if (m_reset != nullptr && m_pulses < kMaxPulses && m_reset->hold(true) == core_os::kOk) {
        ++m_pulses;
        m_pulse = Pulse::Held;
        m_release_us = now_us + kPulseUs;
        m_heard_us = now_us;
    } else {
        fail(Error::Unreachable);
    }
}

void UpdateDriver::awaitRestart(int64_t now_us)
{
    m_step = Step::AwaitReset;
    m_heard_us = now_us;
    m_limit_us = kRestartUs;
}

void UpdateDriver::sessionStarted()
{
    if (m_job == nullptr) {
        return;
    }
    if (m_leaving) {
        left();
        return;
    }
    // After a pulse, ENTER_BOOTLOADER first: it holds the 200 ms window,
    // and an app that started already resets into its bootloader.
    if (m_step != Step::Leave) {
        m_step = m_pulse == Pulse::Released ? Step::Enter : Step::Hello;
    }
    m_not_before_us = INT64_MIN;
    m_drives_done = false;
}

// ---- Requests ----------------------------------------------------------------------

UpdateDriver::Request UpdateDriver::next(int64_t now_us)
{
    if (m_job == nullptr || m_pulse == Pulse::Held || now_us < m_not_before_us) {
        return {};
    }
    switch (m_step) {
    case Step::Hello:
        return {link::msg::kHelloRequest, {}};
    case Step::Enter:
        m_entered = true;
        return {link::msg::kEnterBootloaderRequest, {}};
    case Step::AwaitReset:
        return {};
    case Step::Drives:
        ++m_drive_tries;
        return {link::msg::kPinDriveRequest, {}};
    case Step::Survey:
    case Step::Work:
    case Step::Verify:
        return {link::msg::kUpdateStatusRequest, {}};
    case Step::Begin: {
        const auto &begin = m_job->begin();
        const auto out = m_job->scratch();
        const size_t n = link::encodeUpdateBegin({begin.size, begin.sha256}, out.data(), out.size());
        m_begun = true; // from here on the aux may have erased its image
        return {link::msg::kUpdateBeginRequest, out.first(n)};
    }
    case Step::Stream: {
        const Request request = nextWrite();
        if (request.id == 0U && now_us - m_heard_us >= kIdlePollUs) {
            return {link::msg::kUpdateStatusRequest, {}};
        }
        return request;
    }
    case Step::BootApp:
    case Step::Leave:
        return {link::msg::kBootAppRequest, {}};
    }
    return {};
}

UpdateDriver::Request UpdateDriver::nextWrite()
{
    const uint32_t size = m_job->begin().size;
    const uint32_t from = m_job->consumed();
    if (from == size) {
        return m_job->finishRequested() ? Request{link::msg::kUpdateFinishRequest, {}} : Request{};
    }
    const uint32_t ready = m_job->accepted() - from;
    const uint32_t most = std::min<uint32_t>(link::kMaxUpdateWriteBytes, size - from);
    if (ready < most) {
        return {}; // whole messages only: the ring always takes the rest
    }
    const auto out = m_job->scratch();
    std::array<uint8_t, 4> offset{};
    for (size_t i = 0; i < offset.size(); ++i) {
        offset[i] = static_cast<uint8_t>(from >> (8U * i));
    }
    std::copy(offset.begin(), offset.end(), out.begin());
    m_job->read(from, out.subspan(offset.size(), most));
    m_write_len = most;
    return {link::msg::kUpdateWriteRequest, out.first(offset.size() + most)};
}

// ---- Answers -----------------------------------------------------------------------

void UpdateDriver::answered(uint8_t request, std::span<const uint8_t> body, int64_t now_us)
{
    if (m_job == nullptr) {
        return;
    }
    m_heard_us = now_us;
    m_limit_us = kSilentUs;
    switch (request) {
    case link::msg::kHelloRequest:
        onHello(body);
        break;
    case link::msg::kEnterBootloaderRequest:
        if (m_pulse == Pulse::Released) {
            // The bootloader answers and stays; an app answers and resets,
            // which starts a new session. HELLO tells which.
            m_pulse = Pulse::None;
            m_step = Step::Hello;
            m_not_before_us = now_us + kPollUs;
        } else {
            awaitRestart(now_us);
        }
        break;
    case link::msg::kPinDriveRequest:
        m_drives_done = true;
        if (m_step == Step::Drives) { // else aborted meanwhile
            m_step = Step::Survey;
        }
        break;
    case link::msg::kUpdateStatusRequest:
        m_drive_tries = 0; // the link works at its levels
        onReport(body, now_us);
        break;
    case link::msg::kUpdateBeginRequest:
        onBegin(body, now_us);
        break;
    case link::msg::kUpdateWriteRequest:
        onWrite(body, now_us);
        break;
    default:
        onResult(request, body, now_us);
        break;
    }
}

void UpdateDriver::onHello(std::span<const uint8_t> body)
{
    link::Hello hello;
    if (!link::decodeHello(body.data(), body.size(), hello)) {
        const bool other = !body.empty() && body[0] != link::kVersion;
        fail(other ? Error::LinkVersion : Error::Refused,
             other ? body[0] : static_cast<uint32_t>(link::msg::kHelloRequest) << 8U);
        return;
    }
    const auto &target = m_job->begin().target;
    if (hello.board_id != target.board_id || static_cast<uint8_t>(hello.mcu) != target.mcu_kind) {
        fail(Error::Board, hello.board_id);
        return;
    }
    if (hello.program == link::Program::Bootloader && !m_recovered) {
        if (m_booting) {
            // It never saw that its answer to BOOT_APP arrived, or it did not
            // start the image it installed.
            if (m_boots < kMaxBoots) {
                m_step = Step::BootApp;
            } else {
                fail(Error::StartFailed);
            }
            return;
        }
        if (!m_drives_done && m_drive_tries >= kMaxTries) { // silent after each PIN_DRIVE
            if (m_job->abortRequested()) {
                left();
            } else {
                fail(m_begun ? Error::LinkLost : Error::Unreachable);
            }
            return;
        }
        m_step = m_drives_done ? Step::Survey : Step::Drives;
        return;
    }
    if (m_booting) {
        end(State::Done);
        return;
    }
    if (m_job->abortRequested()) {
        end(State::Idle); // its app runs
        return;
    }
    if (++m_tries > kMaxTries) {
        fail(Error::Unreachable); // its app keeps coming back
        return;
    }
    m_step = Step::Enter;
}

void UpdateDriver::poll(Step step, int64_t now_us)
{
    m_step = step;
    m_not_before_us = now_us + kPollUs;
}

void UpdateDriver::onReport(std::span<const uint8_t> body, int64_t now_us)
{
    using link::UpdateState;
    if (m_step == Step::Leave) {
        return; // aborted while this was under way
    }
    link::UpdateReport report;
    if (!link::decodeUpdateReport(body.data(), body.size(), report)) {
        fail(Error::Refused, static_cast<uint32_t>(link::msg::kUpdateStatusRequest) << 8U);
        return;
    }
    m_job->setHoldReason(static_cast<uint8_t>(report.hold_reason));
    if (m_step == Step::Survey && (!m_acked || report.state == UpdateState::Idle)) {
        // Not this job's update yet, or the aux restarted and forgot it.
        if (m_received && m_job->consumed() != 0U) {
            fail(Error::LinkLost);
        } else {
            if (report.state == UpdateState::Idle) {
                m_begun = false; // UPDATE_BEGIN never arrived
            }
            m_step = Step::Begin;
        }
        return;
    }
    switch (report.state) {
    case UpdateState::Erasing:
        m_job->setErase(report.erase_done, report.erase_total);
        if (!m_received) {
            m_job->setState(State::Erasing);
        }
        poll(Step::Work, now_us);
        break;
    case UpdateState::Receiving:
        m_job->setErase(report.erase_total, report.erase_total);
        receive(report.next_offset);
        break;
    case UpdateState::Programming:
        poll(Step::Work, now_us);
        break;
    case UpdateState::Verifying:
        poll(Step::Verify, now_us);
        break;
    case UpdateState::Installed:
        m_step = Step::BootApp;
        break;
    case UpdateState::Error:
        auxFailed(report);
        break;
    case UpdateState::Idle:
        fail(Error::LinkLost); // it restarted between two answers
        break;
    }
}

bool UpdateDriver::readAck(uint8_t request, std::span<const uint8_t> body, link::UpdateAck &ack)
{
    if (link::decodeUpdateAck(body.data(), body.size(), ack)) {
        return true;
    }
    fail(Error::Refused, static_cast<uint32_t>(request) << 8U);
    return false;
}

void UpdateDriver::onBegin(std::span<const uint8_t> body, int64_t now_us)
{
    link::UpdateAck ack;
    if (!readAck(link::msg::kUpdateBeginRequest, body, ack)) {
        return;
    }
    if (ack.status == link::UpdateStatus::Accepted) {
        m_acked = true;
        m_step = Step::Work;
        if (!m_received) {
            m_job->setState(State::Erasing);
        }
    } else if (ack.status == link::UpdateStatus::Busy) {
        m_step = Step::Begin; // an update that was left finishes its step first
        m_not_before_us = now_us + kPollUs;
    } else {
        // Nothing was erased: start its app again, then report the refusal.
        m_refusal = refusal(link::msg::kUpdateBeginRequest, static_cast<uint8_t>(ack.status));
        m_step = Step::Leave;
    }
}

void UpdateDriver::receive(uint32_t offset)
{
    if (offset > m_job->begin().size) {
        fail(Error::Refused, static_cast<uint32_t>(link::msg::kUpdateStatusRequest) << 8U);
        return;
    }
    if (!m_received) {
        m_received = true;
        m_job->startReceiving(offset);
    } else if (offset < m_job->consumed() || offset > m_job->accepted()) {
        fail(Error::LinkLost); // it needs bytes the ring no longer has
        return;
    } else {
        m_job->consume(offset); // a write whose answer was lost
    }
    m_step = Step::Stream;
}

void UpdateDriver::onWrite(std::span<const uint8_t> body, int64_t now_us)
{
    link::UpdateAck ack;
    if (!readAck(link::msg::kUpdateWriteRequest, body, ack)) {
        return;
    }
    if (ack.status == link::UpdateStatus::Accepted) {
        const uint32_t end = m_job->consumed() + m_write_len;
        if (ack.next_offset == end) {
            m_job->consume(end);
        } else {
            m_step = Step::Work;
        }
    } else {
        // Busy with the last write, or stopped: UPDATE_STATUS tells which.
        poll(Step::Work, now_us);
    }
}

void UpdateDriver::onResult(uint8_t request, std::span<const uint8_t> body, int64_t now_us)
{
    link::UpdateStatus status = link::UpdateStatus::State;
    if (!link::decodeUpdateResult(body.data(), body.size(), status)) {
        fail(Error::Refused, static_cast<uint32_t>(request) << 8U);
        return;
    }
    if (m_step == Step::Leave) {
        if (status == link::UpdateStatus::Busy) {
            m_not_before_us = now_us + kPollUs;
        } else if (status == link::UpdateStatus::Accepted) {
            // It restarts once this answer is acknowledged: keep the session
            // until it does.
            m_leaving = true;
            awaitRestart(now_us);
        } else {
            left(); // it has no image to start
        }
        return;
    }
    if (status == link::UpdateStatus::Busy) {
        m_not_before_us = now_us + kPollUs;
    } else if (request == link::msg::kUpdateFinishRequest) {
        if (status == link::UpdateStatus::Accepted) {
            m_job->setState(State::Verifying);
            m_step = Step::Verify;
        } else {
            poll(Step::Work, now_us); // the last write failed: UPDATE_STATUS says why
        }
    } else if (status == link::UpdateStatus::Accepted) {
        m_booting = true;
        ++m_boots;
        m_job->setState(State::Starting);
        awaitRestart(now_us);
    } else if (m_booting) {
        fail(Error::StartFailed); // it restarted, and holds the new image back
    } else {
        refusedBy(request, static_cast<uint8_t>(status));
    }
}

void UpdateDriver::refused(uint8_t request, bool unsupported, uint8_t reason, int64_t now_us)
{
    if (m_job == nullptr) {
        return;
    }
    m_heard_us = now_us;
    m_limit_us = kSilentUs;
    if (request == link::msg::kPinDriveRequest && (m_step != Step::Drives || m_drive_tries < kMaxTries)) {
        // As ENTER_BOOTLOADER: asked again. An abort goes on without it.
        if (m_step == Step::Drives) {
            m_not_before_us = now_us + 10 * kPollUs;
        }
    } else if (m_step == Step::Leave) {
        left(); // its app answers already
    } else if (unsupported) {
        fail(Error::Unsupported);
    } else if (request == link::msg::kEnterBootloaderRequest && m_tries < kMaxTries) {
        // A motor of its last configuration is still being released.
        ++m_tries;
        m_step = Step::Enter;
        m_not_before_us = now_us + 10 * kPollUs;
    } else if (m_begun && link::msg::isProgramRequest(request) && ++m_tries <= kMaxTries) {
        m_step = Step::Hello; // its app answers: it left the bootloader
    } else {
        refusedBy(request, reason);
    }
}

// ---- The end -----------------------------------------------------------------------

void UpdateDriver::auxFailed(const link::UpdateReport &report)
{
    switch (report.error) {
    case link::UpdateError::Hash:
        fail(Error::Hash);
        break;
    case link::UpdateError::Image:
        fail(Error::Image);
        break;
    case link::UpdateError::Flash:
        fail(Error::Flash, report.flash_sr);
        break;
    default:
        refusedBy(link::msg::kUpdateStatusRequest, static_cast<uint8_t>(report.error));
        break;
    }
}

void UpdateDriver::refusedBy(uint8_t request, uint8_t answer)
{
    fail(Error::Refused, refusal(request, answer));
}

void UpdateDriver::left()
{
    if (m_refusal != 0U && !m_job->abortRequested()) {
        fail(Error::Refused, m_refusal);
    } else {
        end(State::Idle);
    }
}

void UpdateDriver::end(State state)
{
    if (m_pulse == Pulse::Held) {
        (void)m_reset->hold(false);
    }
    core::AuxUpdateJob *job = m_job;
    *this = UpdateDriver{};
    job->setState(state); // last: the config caller may reuse the job now
}

void UpdateDriver::fail(Error error, uint32_t detail)
{
    if (m_pulse == Pulse::Held) {
        (void)m_reset->hold(false);
    }
    core::AuxUpdateJob *job = m_job;
    *this = UpdateDriver{};
    job->fail(error, detail);
}

} // namespace mod_aux_link
