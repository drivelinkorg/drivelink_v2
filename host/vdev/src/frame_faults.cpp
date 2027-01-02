#include "frame_faults.hpp"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <utility>

#include "core/status.hpp"
#include "diag_protocol.hpp"
#include "drivelink/protocol/gen/registry.hpp"

namespace vdev
{
namespace
{
namespace p = drivelink::protocol;
namespace defs = p::defs;

// Whether a core command or its response is `family`'s `op`: both carry them in bytes 2 and 3.
bool isOp(std::span<const uint8_t> payload, defs::Family family, auto op)
{
    return payload.size() >= 4 && payload[2] == static_cast<uint8_t>(family) && payload[3] == static_cast<uint8_t>(op);
}

std::span<const uint8_t> payloadOf(std::span<const uint8_t> frame)
{
    return frame.subspan(p::kStartLen + p::kHeaderLen, frame.size() - p::kOverhead);
}

bool isBootEvent(std::span<const uint8_t> frame)
{
    constexpr size_t kKind = 3; // behind the version and the sequence number
    return frame.size() > p::kOverhead + kKind && frame[p::kStartLen] == defs::msg::kDiagEvent &&
           payloadOf(frame)[kKind] == static_cast<uint8_t>(diag::protocol::EventKind::Boot);
}
} // namespace

const std::array<FrameFaults::Drop, FrameFaults::KindCount> FrameFaults::kDrops{{
    {"drop-disarm"},
    {"drop-reboot"},
    {"drop-aux-update", 1000},
    {"drop-confirm"},
    {"drop-config-reply"},
    {"drop-set-reply"},
    {"drop-confirm-reply"},
    {"drop-action-reply"},
    {"drop-arm-reply"},
}};

std::optional<unsigned> FrameFaults::dropLimit(std::string_view action)
{
    const auto drop = std::ranges::find(kDrops, action, &Drop::action);
    return drop == kDrops.end() ? std::nullopt : std::optional(drop->max);
}

void FrameFaults::setDrops(std::string_view action, unsigned n)
{
    std::lock_guard lock(m_mutex);
    const auto drop = std::ranges::find(m_drops, action, &Drop::action);
    assert(drop != m_drops.end() && n <= drop->max);
    drop->left = n;
}

void FrameFaults::setStalled(bool stalled)
{
    std::lock_guard lock(m_mutex);
    m_stalled = stalled;
}

void FrameFaults::setBootEventLost(bool lost)
{
    std::lock_guard lock(m_mutex);
    m_boot_event_lost = lost;
}

void FrameFaults::setRewrite(std::function<void(std::span<uint8_t>)> rewrite)
{
    std::lock_guard lock(m_mutex);
    m_rewrite = std::move(rewrite);
}

FrameFaults::Counts FrameFaults::counts() const
{
    std::lock_guard lock(m_mutex);
    return m_counts;
}

uint64_t FrameFaults::savesAnswered() const
{
    std::lock_guard lock(m_mutex);
    return m_saves_answered;
}

bool FrameFaults::holding() const
{
    std::lock_guard lock(m_mutex);
    return !m_held.empty();
}

void FrameFaults::clear()
{
    std::lock_guard lock(m_mutex);
    m_scanner.clear();
    m_held.clear();
    m_discarded = m_scanner.counters().discarded_bytes;
}

FrameFaults::Passed FrameFaults::receive(std::span<const uint8_t> bytes, std::vector<uint8_t> &out)
{
    std::lock_guard lock(m_mutex);
    Passed passed;
    while (!bytes.empty())
    {
        size_t space = 0;
        auto *window = m_scanner.writable(space);
        const auto n = std::min(space, bytes.size());
        std::memcpy(window, bytes.data(), n);
        m_scanner.commit(n);
        m_held.insert(m_held.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(n));
        bytes = bytes.subspan(n);
        takeFrames(out, passed);
    }
    return passed;
}

FrameFaults::Passed FrameFaults::release(std::vector<uint8_t> &out)
{
    std::lock_guard lock(m_mutex);
    Passed passed;
    // As Link does with a stale partial frame: a whole frame behind its first byte still counts.
    while (m_scanner.dropStale()) { takeFrames(out, passed); }
    return passed;
}

// Move every byte that the scanner has consumed from m_held to `out`, without the lost frames.
void FrameFaults::takeFrames(std::vector<uint8_t> &out, Passed &passed)
{
    size_t done = 0; // of m_held
    const auto pass = [&](size_t n) {
        if (!m_stalled)
        {
            const auto from = m_held.begin() + static_cast<std::ptrdiff_t>(done);
            out.insert(out.end(), from, from + static_cast<std::ptrdiff_t>(n));
        }
        done += n;
    };
    const auto passNoise = [&] {
        const auto discarded = m_scanner.counters().discarded_bytes;
        pass(discarded - m_discarded);
        m_discarded = discarded;
    };
    p::Scanner::Frame frame;
    while (m_scanner.next(frame))
    {
        passNoise(); // what the scanner skipped in front of the frame
        const auto size = p::frameSize(frame.len);
        if (losesRequest(frame, passed))
        {
            done += size;
            continue;
        }
        if (m_rewrite) { m_rewrite(std::span(m_held).subspan(done, size)); }
        pass(size);
    }
    passNoise();
    m_held.erase(m_held.begin(), m_held.begin() + static_cast<std::ptrdiff_t>(done));
}

// Take one from the requests of `kind` that are still to be lost.
bool FrameFaults::nextRequest(Kind kind)
{
    auto &left = m_drops[kind].left;
    if (left == 0) { return false; }
    --left;
    return true;
}

// Whether this reply of `kind` is the one to lose.
bool FrameFaults::nthReply(Kind kind)
{
    auto &left = m_drops[kind].left;
    return left != 0 && --left == 0;
}

bool FrameFaults::losesRequest(const p::Scanner::Frame &frame, Passed &passed)
{
    if (m_stalled) { return true; }
    if (frame.msg_type == defs::msg::kDisarm)
    {
        ++m_counts.disarms;
        return nextRequest(Disarm);
    }
    if (frame.msg_type >= defs::kCmdGroupChannelFirst &&
        frame.msg_type < defs::kCmdGroupChannelFirst + defs::kCmdGroupChannelCount)
    {
        ++(frame.len == 4 ? m_counts.prefixes : m_counts.values);
        return false;
    }
    if (frame.msg_type == defs::msg::kTimeRequest) { ++passed.pings; }
    if (frame.msg_type != defs::msg::kCoreCommand) { return false; }

    const std::span payload(frame.payload, frame.len);
    using defs::Family;
    using defs::SystemOp;
    if (isOp(payload, Family::System, SystemOp::Disarm)) { return false; }
    if (isOp(payload, Family::System, SystemOp::Reboot))
    {
        ++m_counts.reboots;
        if (nextRequest(Reboot)) { return true; }
    }
    else if (isOp(payload, Family::System, SystemOp::LinkConfirm))
    {
        ++m_counts.confirms;
        if (nextRequest(Confirm)) { return true; }
    }
    else if (payload.size() >= 4 && payload[2] == static_cast<uint8_t>(Family::AuxUpdate))
    {
        if (nextRequest(AuxUpdate)) { return true; }
    }
    else if (isOp(payload, Family::Action, defs::ActionOp::Run)) { ++m_counts.actions; }
    else if (isOp(payload, Family::Param, defs::ParamOp::Set)) { ++m_counts.sets; }
    else if (isOp(payload, Family::System, SystemOp::Save)) { ++passed.saves; }
    ++passed.commands;
    return false;
}

bool FrameFaults::isTimeReply(std::span<const uint8_t> frame)
{
    return frame.size() >= p::kOverhead && frame[p::kStartLen] == defs::msg::kTimeResponse;
}

bool FrameFaults::loses(std::span<const uint8_t> frame)
{
    std::lock_guard lock(m_mutex);
    if (m_boot_event_lost && isBootEvent(frame))
    {
        m_boot_event_lost = false;
        return true;
    }
    if (m_stalled) { return true; }
    if (frame.size() < p::kOverhead || frame[p::kStartLen] != defs::msg::kCoreResponse) { return false; }
    const auto payload = payloadOf(frame);
    using defs::Family;
    using defs::SystemOp;
    if (isOp(payload, Family::Param, defs::ParamOp::Set)) { return nthReply(SetReply); }
    if (isOp(payload, Family::System, SystemOp::LinkConfirm)) { return nthReply(ConfirmReply); }
    if (isOp(payload, Family::Action, defs::ActionOp::Run)) { return nthReply(ActionReply); }
    if (isOp(payload, Family::Group, defs::GroupOp::CmdConfig)) { return nthReply(ConfigReply); }
    if (isOp(payload, Family::System, SystemOp::Arm))
    {
        // An ARM that was refused is answered and not counted.
        return payload.size() > 4 && payload[4] == static_cast<uint8_t>(core::Result::Ok) && nthReply(ArmReply);
    }
    if (isOp(payload, Family::System, SystemOp::Save)) { ++m_saves_answered; }
    return false;
}

} // namespace vdev
