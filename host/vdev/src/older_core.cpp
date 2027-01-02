#include "older_core.hpp"

#include "diag_protocol.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/wire_codec.hpp"
#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>

namespace vdev
{
namespace
{
namespace p = drivelink::protocol;
namespace defs = p::defs;
namespace msg = defs::msg;
using Payload = std::vector<uint8_t>;

constexpr uint8_t kRefused = 0; // no core or diag version
constexpr size_t kHeader = p::core_wire::kResponseHeader;
constexpr size_t kS3IdBytes = 6;

Payload payloadOf(std::span<const uint8_t> frame)
{
    const auto payload = frame.subspan(p::kStartLen + p::kHeaderLen, frame.size() - p::kOverhead);
    return {payload.begin(), payload.end()};
}
std::vector<uint8_t> encode(uint8_t type, const Payload &payload)
{
    std::vector<uint8_t> frame(p::frameSize(payload.size()));
    p::encodeFrame(frame.data(), frame.size(), type, payload.data(), payload.size());
    return frame;
}
void erase(Payload &payload, size_t at, size_t n = 1)
{
    const auto from = payload.begin() + static_cast<std::ptrdiff_t>(at);
    payload.erase(from, from + static_cast<std::ptrdiff_t>(n));
}
bool isCommandStream(uint8_t type)
{
    return type >= defs::kCmdGroupChannelFirst && type < defs::kCmdGroupChannelFirst + defs::kCmdGroupChannelCount;
}

// v12: the device ID has no length, and the reply ends with link_trial_ms.
void infoToV12(Payload &reply, uint8_t version)
{
    reply.at(kHeader) = version;
    p::wire::Reader r(reply.data() + kHeader, reply.size() - kHeader);
    const auto skip = [&r](size_t n) { while (n-- > 0) { (void)r.readU8(); } };
    skip(1);
    skip(r.readU16Le()); // the firmware version
    skip(r.readU16Le()); // the build ID
    skip(4 + 4 + 2 + 1 + 1);
    for (auto loops = r.readU8(); loops > 0; --loops)
    {
        skip(1);
        skip(r.readU16Le());
        skip(4 + 1);
    }
    const auto id_length = reply.size() - r.remaining();
    if (r.readU8() != kS3IdBytes) { throw std::runtime_error("an older core needs a device ID of 6 bytes"); }
    skip(kS3IdBytes);
    skip(r.readU8()); // the name
    skip(4);
    erase(reply, reply.size() - r.remaining(), r.remaining());
    erase(reply, id_length);
}
} // namespace

OlderCore::OlderCore(unsigned version)
{
    if (version != 12) { throw std::runtime_error("vdev knows no core version " + std::to_string(version) + " (only 12)"); }
    m_core = 12;
    m_diag = 3;
}

void OlderCore::toDevice(std::span<uint8_t> frame) const
{
    const auto type = frame[p::kStartLen];
    const bool core = type == msg::kCoreCommand || type == msg::kDisarm || isCommandStream(type);
    auto payload = payloadOf(frame);
    if (payload.empty() || (!core && type != msg::kDiagQuery)) { return; }
    const auto mine = core ? m_core : m_diag;
    const auto current = core ? p::core_wire::kVersion : diag::protocol::kProtocolVersion;
    payload[0] = payload[0] == mine ? current : kRefused;
    std::ranges::copy(encode(type, payload), frame.begin());
}

std::vector<uint8_t> OlderCore::fromDevice(std::span<const uint8_t> frame) const
{
    const auto type = frame[p::kStartLen];
    auto payload = payloadOf(frame);
    if (type == msg::kDiagEvent || type == msg::kDiagQueryResponse)
    {
        payload.at(0) = m_diag;
        // A Record has no error_category: prefix 5, timestamp 8, severity, source, instance, code 2.
        constexpr size_t kKind = 3, kCategory = 18;
        if (type == msg::kDiagEvent && payload.at(kKind) == static_cast<uint8_t>(diag::protocol::EventKind::Record))
        {
            erase(payload, kCategory);
        }
        return encode(type, payload);
    }
    const bool stream = type >= defs::kSubGroupChannelFirst && type < defs::kSubGroupChannelFirst + defs::kSubGroupChannelCount;
    if (type != msg::kCoreResponse && type != msg::kCoreEvent && type != msg::kStatusStream && !stream)
    {
        return {frame.begin(), frame.end()}; // time has one version
    }
    payload.at(0) = m_core;
    if (type != msg::kCoreResponse) { return encode(type, payload); }
    const auto is = [&](defs::Family family, auto op) {
        return payload.at(2) == static_cast<uint8_t>(family) && payload.at(3) == static_cast<uint8_t>(op);
    };
    const bool accepted = payload.at(4) == static_cast<uint8_t>(defs::Result::Ok);
    if (accepted && is(defs::Family::System, defs::SystemOp::GetInfo)) { infoToV12(payload, m_core); }
    // STATUS has no error_category: four flags, three u32, chunk_bytes u16, window.
    if (accepted && is(defs::Family::Ota, defs::OtaOp::Status)) { erase(payload, kHeader + 4 + 12 + 2 + 1); }
    if (payload.at(5) == static_cast<uint8_t>(defs::Detail::OtaBackend)) { payload.resize(kHeader); }
    return encode(type, payload);
}

} // namespace vdev
