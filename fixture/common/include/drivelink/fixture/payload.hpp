#pragma once

#include "drivelink/fixture/payload_io.hpp"
#include "drivelink/fixture/protocol.hpp"

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace drivelink::fixture {

template <class T, class Msg>
concept Is = std::same_as<std::remove_const_t<T>, Msg>;

// The messages with a counted array or a value to check, in the order of docs/protocol.md.
// encodePayload() and decodePayload() both follow these lists, and a condition in one refuses
// the payload both ways. Every other message follows its struct in protocol.hpp.

bool fields(auto &io, Is<HelloResponse> auto &m)
{
    return io(m.status, m.proto_ver, m.sys_clk_hz, m.capture_tick_hz, m.capabilities) &&
           io.items(m.board_id, m.board_id.size()) &&
           io.counted(m.fw_ver_len, m.fw_ver) && m.fw_ver_len != 0U &&
           io.counted(m.channel_count, m.channels);
}

bool fields(auto &io, Is<SelfQualResponse> auto &m)
{
    return io(m.status, m.overall_pass, m.handoff_ok, m.clk_window_us, m.clk_measured_ticks,
              m.clk_expected_ticks, m.clk_pass, m.quad_tx_underruns) &&
           io.counted(m.pwm_count, m.pwm) &&
           io.counted(m.quad_count, m.quad);
}

bool fields(auto &io, Is<CaptureStopResponse> auto &m)
{
    return io(m.status, m.stop_uptime_us) && io.counted(m.count, m.channels);
}

bool fields(auto &io, Is<CaptureReadResponse> auto &m)
{
    return io(m.status, m.uptime_us) && io.counted(m.count, m.channels);
}

bool fields(auto &io, Is<BulkEdgeStreamPacket> auto &m)
{
    return io(m.chan, m.flags, m.dropped, m.count, m.base_tick) &&
           m.chan < kMaxCaptureChannels && (m.flags & ~BulkEdgeFinalFlush) == 0U &&
           (m.base_tick & 0x7FFFFFFFULL) == 0U && io.items(m.raw_words, m.count);
}

/// Write a message's payload into `buf`.
/// @return Its length, or 0 when a value is out of range or it doesn't fit `cap` or
/// kMaxPayload. `buf` may then hold part of it.
template <class Msg>
size_t encodePayload(const Msg &msg, uint8_t *buf, size_t cap)
{
    PayloadWriter writer(buf, std::min(cap, kMaxPayload));
    return fields(writer, msg) ? writer.used() : 0U;
}

/// Read a message from a payload of exactly its length. On false `msg` may be partly filled.
template <class Msg>
bool decodePayload(const uint8_t *buf, size_t len, Msg &msg)
{
    if (!buf && len != 0U) {
        return false;
    }
    msg = Msg{};
    PayloadReader reader(buf, len);
    return fields(reader, msg) && reader.atEnd();
}

} // namespace drivelink::fixture
