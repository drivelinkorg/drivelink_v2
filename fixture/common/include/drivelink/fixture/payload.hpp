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

// The fields of each message, in the order of docs/protocol.md. encodePayload() and
// decodePayload() both follow these lists; a condition in one refuses the payload both ways.
bool fields(auto &, Is<EmptyRequest> auto &) { return true; }
bool fields(auto &io, Is<ChannelEntry> auto &m) { return io(m.role_id, m.kind, m.pin_a, m.pin_b); }
bool fields(auto &io, Is<HelloResponse> auto &m)
{
    return io(m.status, m.proto_ver, m.sys_clk_hz, m.capture_tick_hz, m.capabilities) &&
           io.items(m.board_id, m.board_id.size()) &&
           io(m.fw_ver_len) && m.fw_ver_len != 0U && io.items(m.fw_ver, m.fw_ver_len) &&
           io(m.channel_count) && io.items(m.channels, m.channel_count);
}
bool fields(auto &io, Is<ResetTargetRequest> auto &m) { return io(m.target_id, m.action, m.pulse_ms, m.boot_hold_ms); }
bool fields(auto &io, Is<ResetTargetResponse> auto &m) { return io(m.status, m.target_id, m.lines_state); }
bool fields(auto &io, Is<PwmQualResult> auto &m)
{
    return io(m.target_hz, m.target_duty_ppm, m.measured_period_ticks, m.measured_high_ticks, m.edges, m.pass);
}
bool fields(auto &io, Is<QuadQualResult> auto &m)
{
    return io(m.target_edge_hz, m.measured_edges, m.period_ticks, m.phase_ticks, m.direction, m.pass);
}
bool fields(auto &io, Is<SelfQualResponse> auto &m)
{
    return io(m.status, m.overall_pass, m.handoff_ok, m.clk_window_us, m.clk_measured_ticks,
              m.clk_expected_ticks, m.clk_pass, m.quad_tx_underruns) &&
           io(m.pwm_count) && io.items(m.pwm, m.pwm_count) &&
           io(m.quad_count) && io.items(m.quad, m.quad_count);
}
bool fields(auto &io, Is<RebootToBootselRequest> auto &m) { return io(m.magic); }
bool fields(auto &io, Is<GetClockResponse> auto &m) { return io(m.status, m.uptime_us, m.sys_clk_hz); }
bool fields(auto &io, Is<GpioConfigRequest> auto &m) { return io(m.pin, m.mode, m.initial_level); }
bool fields(auto &io, Is<GpioConfigResponse> auto &m) { return io(m.status, m.pin, m.mode, m.level); }
bool fields(auto &io, Is<GpioReadRequest> auto &m) { return io(m.pin_mask); }
bool fields(auto &io, Is<GpioReadResponse> auto &m) { return io(m.status, m.levels_mask, m.uptime_us); }
bool fields(auto &io, Is<GpioWriteRequest> auto &m) { return io(m.pin, m.level); }
bool fields(auto &io, Is<GpioWriteResponse> auto &m) { return io(m.status, m.pin, m.level, m.uptime_us); }
bool fields(auto &io, Is<QuadStartRequest> auto &m)
{
    return io(m.edge_hz, m.dir, m.edge_count, m.glitch_width_ns, m.glitch_every_n, m.glitch_chan_mask, m.target_id);
}
bool fields(auto &io, Is<QuadStartResponse> auto &m)
{
    return io(m.status, m.actual_edge_hz, m.actual_glitch_ns, m.start_uptime_us);
}
bool fields(auto &io, Is<QuadStopResponse> auto &m)
{
    return io(m.status, m.edges_emitted, m.glitches_emitted, m.tx_underrun_count);
}
bool fields(auto &io, Is<QuadStatusResponse> auto &m)
{
    return io(m.status, m.active, m.edges_emitted, m.glitches_emitted, m.tx_underrun_count);
}
bool fields(auto &io, Is<QuadGlitchRequest> auto &m) { return io(m.chan_mask, m.width_ns, m.gap_ns, m.count, m.target_id); }
bool fields(auto &io, Is<QuadGlitchResponse> auto &m)
{
    return io(m.status, m.actual_width_ns, m.emitted, m.tx_underrun_count);
}
bool fields(auto &io, Is<CaptureStartRequest> auto &m) { return io(m.chan_mask, m.flags); }
bool fields(auto &io, Is<CaptureStartResponse> auto &m)
{
    return io(m.status, m.active_mask, m.start_uptime_us, m.initial_levels);
}
bool fields(auto &io, Is<ChannelSummary> auto &m)
{
    return io(m.chan, m.initial_level, m.final_level, m.overflow_count, m.edges, m.cycles,
              m.min_period_ticks, m.max_period_ticks, m.period_sum_ticks,
              m.min_high_ticks, m.max_high_ticks, m.high_sum_ticks);
}
bool fields(auto &io, Is<CaptureStopResponse> auto &m)
{
    return io(m.status, m.stop_uptime_us, m.count) && io.items(m.channels, m.count);
}
bool fields(auto &io, Is<CaptureReadRequest> auto &m) { return io(m.chan_mask, m.reset_summary); }
bool fields(auto &io, Is<CaptureReadResponse> auto &m)
{
    return io(m.status, m.uptime_us, m.count) && io.items(m.channels, m.count);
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
    msg = Msg{};
    PayloadReader reader(buf, len);
    return fields(reader, msg) && reader.atEnd();
}

} // namespace drivelink::fixture
