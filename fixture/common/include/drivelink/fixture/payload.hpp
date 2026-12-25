#pragma once

#include "drivelink/fixture/payload_io.hpp"
#include "drivelink/fixture/protocol.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace drivelink::fixture {

// Each message lists its fields once, in the order of docs/protocol.md; encodePayload() and
// decodePayload() both follow that list. A check in the list refuses the payload both ways.

template <class Io, class Msg>
using MsgRef = typename Io::template Ref<Msg>;

template <class Io>
bool fields(Io &, MsgRef<Io, EmptyRequest>) { return true; }

template <class Io>
bool fields(Io &io, MsgRef<Io, ChannelEntry> m) { return io(m.role_id, m.kind, m.pin_a, m.pin_b); }

template <class Io>
bool fields(Io &io, MsgRef<Io, HelloResponse> m)
{
    return io(m.status, m.proto_ver, m.sys_clk_hz, m.capture_tick_hz, m.capabilities) &&
           io.items(m.board_id, m.board_id.size()) &&
           io(m.fw_ver_len) && m.fw_ver_len != 0U && io.items(m.fw_ver, m.fw_ver_len) &&
           io(m.channel_count) && io.items(m.channels, m.channel_count);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, ResetTargetRequest> m)
{
    return io(m.target_id, m.action, m.pulse_ms, m.boot_hold_ms);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, ResetTargetResponse> m) { return io(m.status, m.target_id, m.lines_state); }

template <class Io>
bool fields(Io &io, MsgRef<Io, PwmQualResult> m)
{
    return io(m.target_hz, m.target_duty_ppm, m.measured_period_ticks, m.measured_high_ticks, m.edges, m.pass);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, QuadQualResult> m)
{
    return io(m.target_edge_hz, m.measured_edges, m.period_ticks, m.phase_ticks, m.direction, m.pass);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, SelfQualResponse> m)
{
    return io(m.status, m.overall_pass, m.handoff_ok, m.clk_window_us, m.clk_measured_ticks,
              m.clk_expected_ticks, m.clk_pass, m.quad_tx_underruns) &&
           io(m.pwm_count) && io.items(m.pwm, m.pwm_count) &&
           io(m.quad_count) && io.items(m.quad, m.quad_count);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, RebootToBootselRequest> m) { return io(m.magic); }

template <class Io>
bool fields(Io &io, MsgRef<Io, GetClockResponse> m) { return io(m.status, m.uptime_us, m.sys_clk_hz); }

template <class Io>
bool fields(Io &io, MsgRef<Io, GpioConfigRequest> m) { return io(m.pin, m.mode, m.initial_level); }

template <class Io>
bool fields(Io &io, MsgRef<Io, GpioConfigResponse> m) { return io(m.status, m.pin, m.mode, m.level); }

template <class Io>
bool fields(Io &io, MsgRef<Io, GpioReadRequest> m) { return io(m.pin_mask); }

template <class Io>
bool fields(Io &io, MsgRef<Io, GpioReadResponse> m) { return io(m.status, m.levels_mask, m.uptime_us); }

template <class Io>
bool fields(Io &io, MsgRef<Io, GpioWriteRequest> m) { return io(m.pin, m.level); }

template <class Io>
bool fields(Io &io, MsgRef<Io, GpioWriteResponse> m) { return io(m.status, m.pin, m.level, m.uptime_us); }

template <class Io>
bool fields(Io &io, MsgRef<Io, QuadStartRequest> m)
{
    return io(m.edge_hz, m.dir, m.edge_count, m.glitch_width_ns, m.glitch_every_n, m.glitch_chan_mask,
              m.target_id);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, QuadStartResponse> m)
{
    return io(m.status, m.actual_edge_hz, m.actual_glitch_ns, m.start_uptime_us);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, QuadStopResponse> m)
{
    return io(m.status, m.edges_emitted, m.glitches_emitted, m.tx_underrun_count);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, QuadStatusResponse> m)
{
    return io(m.status, m.active, m.edges_emitted, m.glitches_emitted, m.tx_underrun_count);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, QuadGlitchRequest> m)
{
    return io(m.chan_mask, m.width_ns, m.gap_ns, m.count, m.target_id);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, QuadGlitchResponse> m)
{
    return io(m.status, m.actual_width_ns, m.emitted, m.tx_underrun_count);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, CaptureStartRequest> m) { return io(m.chan_mask, m.flags); }

template <class Io>
bool fields(Io &io, MsgRef<Io, CaptureStartResponse> m)
{
    return io(m.status, m.active_mask, m.start_uptime_us, m.initial_levels);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, ChannelSummary> m)
{
    return io(m.chan, m.initial_level, m.final_level, m.overflow_count, m.edges, m.cycles,
              m.min_period_ticks, m.max_period_ticks, m.period_sum_ticks,
              m.min_high_ticks, m.max_high_ticks, m.high_sum_ticks);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, CaptureStopResponse> m)
{
    return io(m.status, m.stop_uptime_us, m.count) && io.items(m.channels, m.count);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, CaptureReadRequest> m) { return io(m.chan_mask, m.reset_summary); }

template <class Io>
bool fields(Io &io, MsgRef<Io, CaptureReadResponse> m)
{
    return io(m.status, m.uptime_us, m.count) && io.items(m.channels, m.count);
}

template <class Io>
bool fields(Io &io, MsgRef<Io, BulkEdgeStreamPacket> m)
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
