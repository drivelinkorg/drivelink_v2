#include "drivelink/fixture/codec.hpp"

#include "drivelink/fixture/cobs.hpp"
#include "drivelink/fixture/crc16.hpp"

#include <cstring>

namespace drivelink::fixture {
namespace {

constexpr size_t kChannelSummaryBytes = 47U;

void writeU16(uint8_t *dst, size_t &off, uint16_t v)
{
    dst[off++] = static_cast<uint8_t>(v & 0xFFU);
    dst[off++] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
}

void writeU32(uint8_t *dst, size_t &off, uint32_t v)
{
    dst[off++] = static_cast<uint8_t>(v & 0xFFU);
    dst[off++] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
    dst[off++] = static_cast<uint8_t>((v >> 16U) & 0xFFU);
    dst[off++] = static_cast<uint8_t>((v >> 24U) & 0xFFU);
}

void writeU64(uint8_t *dst, size_t &off, uint64_t v)
{
    writeU32(dst, off, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
    writeU32(dst, off, static_cast<uint32_t>((v >> 32U) & 0xFFFFFFFFULL));
}

uint16_t readU16(const uint8_t *src, size_t &off)
{
    const uint16_t v = static_cast<uint16_t>(src[off]) |
                       (static_cast<uint16_t>(src[off + 1]) << 8U);
    off += 2;
    return v;
}

uint32_t readU32(const uint8_t *src, size_t &off)
{
    const uint32_t v = static_cast<uint32_t>(src[off]) |
                       (static_cast<uint32_t>(src[off + 1]) << 8U) |
                       (static_cast<uint32_t>(src[off + 2]) << 16U) |
                       (static_cast<uint32_t>(src[off + 3]) << 24U);
    off += 4;
    return v;
}

uint64_t readU64(const uint8_t *src, size_t &off)
{
    const uint64_t lo = readU32(src, off);
    const uint64_t hi = readU32(src, off);
    return lo | (hi << 32U);
}

void writeChannelSummary(const ChannelSummary &s, uint8_t *buf, size_t &off)
{
    buf[off++] = s.chan;
    buf[off++] = s.initial_level;
    buf[off++] = s.final_level;
    writeU32(buf, off, s.overflow_count);
    writeU32(buf, off, s.edges);
    writeU32(buf, off, s.cycles);
    writeU32(buf, off, s.min_period_ticks);
    writeU32(buf, off, s.max_period_ticks);
    writeU64(buf, off, s.period_sum_ticks);
    writeU32(buf, off, s.min_high_ticks);
    writeU32(buf, off, s.max_high_ticks);
    writeU64(buf, off, s.high_sum_ticks);
}

void readChannelSummary(const uint8_t *buf, size_t &off, ChannelSummary &s)
{
    s.chan = buf[off++];
    s.initial_level = buf[off++];
    s.final_level = buf[off++];
    s.overflow_count = readU32(buf, off);
    s.edges = readU32(buf, off);
    s.cycles = readU32(buf, off);
    s.min_period_ticks = readU32(buf, off);
    s.max_period_ticks = readU32(buf, off);
    s.period_sum_ticks = readU64(buf, off);
    s.min_high_ticks = readU32(buf, off);
    s.max_high_ticks = readU32(buf, off);
    s.high_sum_ticks = readU64(buf, off);
}

} // namespace

size_t encodeFrame(uint8_t msg_type,
                   uint16_t seq,
                   uint8_t flags,
                   const uint8_t *payload,
                   size_t payload_len,
                   uint8_t *out,
                   size_t out_cap)
{
    if (!out || payload_len > kMaxPayload || (payload_len > 0 && !payload)) {
        return 0;
    }

    std::array<uint8_t, kMaxFrameBytes> raw{};
    size_t off = 0;
    raw[off++] = msg_type;
    writeU16(raw.data(), off, seq);
    raw[off++] = flags;
    if (payload_len > 0) {
        std::memcpy(raw.data() + off, payload, payload_len);
        off += payload_len;
    }
    const uint16_t crc = crc16Ccitt(raw.data(), off);
    writeU16(raw.data(), off, crc);

    const size_t need_cobs = cobsMaxEncodedSize(off);
    if (out_cap < need_cobs + 1U) {
        return 0;
    }
    const size_t enc_len = cobsEncode(raw.data(), off, out, out_cap - 1U);
    if (enc_len == 0) {
        return 0;
    }
    out[enc_len] = 0x00;
    return enc_len + 1U;
}

bool decodeFrame(const uint8_t *encoded,
                 size_t encoded_len,
                 uint8_t *scratch,
                 size_t scratch_cap,
                 DecodedFrame &out)
{
    if (!encoded || !scratch || encoded_len == 0) {
        return false;
    }
    const size_t raw_len = cobsDecode(encoded, encoded_len, scratch, scratch_cap);
    if (raw_len < kFrameHeaderLen + kFrameCrcLen || raw_len > kMaxFrameBytes) {
        return false;
    }
    const size_t body_len = raw_len - kFrameCrcLen;
    size_t crc_off = body_len;
    const uint16_t got_crc = readU16(scratch, crc_off);
    const uint16_t calc_crc = crc16Ccitt(scratch, body_len);
    if (got_crc != calc_crc) {
        return false;
    }

    size_t hdr_off = 0;
    out.msg_type = scratch[hdr_off++];
    out.seq = readU16(scratch, hdr_off);
    out.flags = scratch[hdr_off++];
    out.payload = scratch + kFrameHeaderLen;
    out.payload_len = body_len - kFrameHeaderLen;
    return true;
}

size_t encodeStatusResponse(uint8_t rsp_type, uint16_t seq, Status status, uint8_t *out, size_t out_cap)
{
    const uint8_t s = static_cast<uint8_t>(status);
    return encodeFrame(rsp_type, seq, 0, &s, 1, out, out_cap);
}

size_t encodeHelloPayload(const HelloResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || rsp.fw_ver_len == 0 || rsp.fw_ver_len > kMaxFwVersionLen ||
        rsp.channel_count > kMaxChannels) {
        return 0;
    }
    const size_t needed = 1U + 2U + 4U + 4U + 4U + kBoardIdLen + 1U + rsp.fw_ver_len + 1U +
                          static_cast<size_t>(rsp.channel_count) * 4U;
    if (needed > cap || needed > kMaxPayload) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    writeU16(buf, off, rsp.proto_ver);
    writeU32(buf, off, rsp.sys_clk_hz);
    writeU32(buf, off, rsp.capture_tick_hz);
    writeU32(buf, off, rsp.capabilities);
    std::memcpy(buf + off, rsp.board_id.data(), kBoardIdLen);
    off += kBoardIdLen;
    buf[off++] = rsp.fw_ver_len;
    std::memcpy(buf + off, rsp.fw_ver.data(), rsp.fw_ver_len);
    off += rsp.fw_ver_len;
    buf[off++] = rsp.channel_count;
    for (size_t i = 0; i < rsp.channel_count; ++i) {
        buf[off++] = rsp.channels[i].role_id;
        buf[off++] = rsp.channels[i].kind;
        buf[off++] = rsp.channels[i].pin_a;
        buf[off++] = rsp.channels[i].pin_b;
    }
    return off;
}

bool decodeHelloPayload(const uint8_t *buf, size_t len, HelloResponse &rsp)
{
    const size_t min_len = 1U + 2U + 4U + 4U + 4U + kBoardIdLen + 1U + 1U;
    if (!buf || len < min_len) {
        return false;
    }
    rsp = HelloResponse{};
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.proto_ver = readU16(buf, off);
    rsp.sys_clk_hz = readU32(buf, off);
    rsp.capture_tick_hz = readU32(buf, off);
    rsp.capabilities = readU32(buf, off);
    std::memcpy(rsp.board_id.data(), buf + off, kBoardIdLen);
    off += kBoardIdLen;
    rsp.fw_ver_len = buf[off++];
    if (rsp.fw_ver_len == 0 || rsp.fw_ver_len > kMaxFwVersionLen || off + rsp.fw_ver_len + 1U > len) {
        return false;
    }
    std::memcpy(rsp.fw_ver.data(), buf + off, rsp.fw_ver_len);
    off += rsp.fw_ver_len;
    rsp.channel_count = buf[off++];
    if (rsp.channel_count > kMaxChannels || off + static_cast<size_t>(rsp.channel_count) * 4U != len) {
        return false;
    }
    for (size_t i = 0; i < rsp.channel_count; ++i) {
        rsp.channels[i].role_id = buf[off++];
        rsp.channels[i].kind = buf[off++];
        rsp.channels[i].pin_a = buf[off++];
        rsp.channels[i].pin_b = buf[off++];
    }
    return true;
}

size_t encodeResetTargetPayload(const ResetTargetRequest &req, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 6U) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = req.target_id;
    buf[off++] = static_cast<uint8_t>(req.action);
    writeU16(buf, off, req.pulse_ms);
    writeU16(buf, off, req.boot_hold_ms);
    return off;
}

bool decodeResetTargetPayload(const uint8_t *buf, size_t len, ResetTargetRequest &req)
{
    if (!buf || len != 6U) {
        return false;
    }
    size_t off = 0;
    req.target_id = buf[off++];
    req.action = static_cast<ResetAction>(buf[off++]);
    req.pulse_ms = readU16(buf, off);
    req.boot_hold_ms = readU16(buf, off);
    return true;
}

size_t encodeResetTargetResponsePayload(const ResetTargetResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 3U) {
        return 0;
    }
    buf[0] = static_cast<uint8_t>(rsp.status);
    buf[1] = rsp.target_id;
    buf[2] = rsp.lines_state;
    return 3U;
}

bool decodeResetTargetResponsePayload(const uint8_t *buf, size_t len, ResetTargetResponse &rsp)
{
    if (!buf || len != 3U) {
        return false;
    }
    rsp.status = static_cast<Status>(buf[0]);
    rsp.target_id = buf[1];
    rsp.lines_state = buf[2];
    return true;
}

size_t encodeSelfQualPayload(const SelfQualResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || rsp.pwm_count > kMaxPwmQualChecks || rsp.quad_count > kMaxQuadQualChecks) {
        return 0;
    }
    const size_t needed = 21U + static_cast<size_t>(rsp.pwm_count) * 21U +
                          1U + static_cast<size_t>(rsp.quad_count) * 18U;
    if (needed > cap || needed > kMaxPayload) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    buf[off++] = rsp.overall_pass;
    buf[off++] = rsp.handoff_ok;
    writeU32(buf, off, rsp.clk_window_us);
    writeU32(buf, off, rsp.clk_measured_ticks);
    writeU32(buf, off, rsp.clk_expected_ticks);
    buf[off++] = rsp.clk_pass;
    writeU32(buf, off, rsp.quad_tx_underruns);
    buf[off++] = rsp.pwm_count;
    for (size_t i = 0; i < rsp.pwm_count; ++i) {
        const auto &p = rsp.pwm[i];
        writeU32(buf, off, p.target_hz);
        writeU32(buf, off, p.target_duty_ppm);
        writeU32(buf, off, p.measured_period_ticks);
        writeU32(buf, off, p.measured_high_ticks);
        writeU32(buf, off, p.edges);
        buf[off++] = p.pass;
    }
    buf[off++] = rsp.quad_count;
    for (size_t i = 0; i < rsp.quad_count; ++i) {
        const auto &q = rsp.quad[i];
        writeU32(buf, off, q.target_edge_hz);
        writeU32(buf, off, q.measured_edges);
        writeU32(buf, off, q.period_ticks);
        writeU32(buf, off, q.phase_ticks);
        buf[off++] = static_cast<uint8_t>(q.direction);
        buf[off++] = q.pass;
    }
    return off;
}

bool decodeSelfQualPayload(const uint8_t *buf, size_t len, SelfQualResponse &rsp)
{
    if (!buf || len < 22U) {
        return false;
    }
    rsp = SelfQualResponse{};
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.overall_pass = buf[off++];
    rsp.handoff_ok = buf[off++];
    rsp.clk_window_us = readU32(buf, off);
    rsp.clk_measured_ticks = readU32(buf, off);
    rsp.clk_expected_ticks = readU32(buf, off);
    rsp.clk_pass = buf[off++];
    rsp.quad_tx_underruns = readU32(buf, off);
    rsp.pwm_count = buf[off++];
    if (rsp.pwm_count > kMaxPwmQualChecks || off + static_cast<size_t>(rsp.pwm_count) * 21U + 1U > len) {
        return false;
    }
    for (size_t i = 0; i < rsp.pwm_count; ++i) {
        auto &p = rsp.pwm[i];
        p.target_hz = readU32(buf, off);
        p.target_duty_ppm = readU32(buf, off);
        p.measured_period_ticks = readU32(buf, off);
        p.measured_high_ticks = readU32(buf, off);
        p.edges = readU32(buf, off);
        p.pass = buf[off++];
    }
    rsp.quad_count = buf[off++];
    if (rsp.quad_count > kMaxQuadQualChecks || off + static_cast<size_t>(rsp.quad_count) * 18U != len) {
        return false;
    }
    for (size_t i = 0; i < rsp.quad_count; ++i) {
        auto &q = rsp.quad[i];
        q.target_edge_hz = readU32(buf, off);
        q.measured_edges = readU32(buf, off);
        q.period_ticks = readU32(buf, off);
        q.phase_ticks = readU32(buf, off);
        q.direction = static_cast<int8_t>(buf[off++]);
        q.pass = buf[off++];
    }
    return true;
}

size_t encodeRebootToBootselPayload(uint32_t magic, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 4U) {
        return 0;
    }
    size_t off = 0;
    writeU32(buf, off, magic);
    return off;
}

bool decodeRebootToBootselPayload(const uint8_t *buf, size_t len, uint32_t &magic)
{
    if (!buf || len != 4U) {
        return false;
    }
    size_t off = 0;
    magic = readU32(buf, off);
    return true;
}

size_t encodeGetClockResponsePayload(const GetClockResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 13U) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    writeU64(buf, off, rsp.uptime_us);
    writeU32(buf, off, rsp.sys_clk_hz);
    return off;
}

bool decodeGetClockResponsePayload(const uint8_t *buf, size_t len, GetClockResponse &rsp)
{
    if (!buf || len != 13U) {
        return false;
    }
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.uptime_us = readU64(buf, off);
    rsp.sys_clk_hz = readU32(buf, off);
    return true;
}

size_t encodeGpioConfigPayload(const GpioConfigRequest &req, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 3U) {
        return 0;
    }
    buf[0] = req.pin;
    buf[1] = static_cast<uint8_t>(req.mode);
    buf[2] = req.initial_level;
    return 3U;
}

bool decodeGpioConfigPayload(const uint8_t *buf, size_t len, GpioConfigRequest &req)
{
    if (!buf || len != 3U) {
        return false;
    }
    req.pin = buf[0];
    req.mode = static_cast<GpioMode>(buf[1]);
    req.initial_level = buf[2];
    return true;
}

size_t encodeGpioConfigResponsePayload(const GpioConfigResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 4U) {
        return 0;
    }
    buf[0] = static_cast<uint8_t>(rsp.status);
    buf[1] = rsp.pin;
    buf[2] = static_cast<uint8_t>(rsp.mode);
    buf[3] = rsp.level;
    return 4U;
}

bool decodeGpioConfigResponsePayload(const uint8_t *buf, size_t len, GpioConfigResponse &rsp)
{
    if (!buf || len != 4U) {
        return false;
    }
    rsp.status = static_cast<Status>(buf[0]);
    rsp.pin = buf[1];
    rsp.mode = static_cast<GpioMode>(buf[2]);
    rsp.level = buf[3];
    return true;
}

size_t encodeGpioReadPayload(const GpioReadRequest &req, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 4U) {
        return 0;
    }
    size_t off = 0;
    writeU32(buf, off, req.pin_mask);
    return off;
}

bool decodeGpioReadPayload(const uint8_t *buf, size_t len, GpioReadRequest &req)
{
    if (!buf || len != 4U) {
        return false;
    }
    size_t off = 0;
    req.pin_mask = readU32(buf, off);
    return true;
}

size_t encodeGpioReadResponsePayload(const GpioReadResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 13U) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    writeU32(buf, off, rsp.levels_mask);
    writeU64(buf, off, rsp.uptime_us);
    return off;
}

bool decodeGpioReadResponsePayload(const uint8_t *buf, size_t len, GpioReadResponse &rsp)
{
    if (!buf || len != 13U) {
        return false;
    }
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.levels_mask = readU32(buf, off);
    rsp.uptime_us = readU64(buf, off);
    return true;
}

size_t encodeGpioWritePayload(const GpioWriteRequest &req, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 2U) {
        return 0;
    }
    buf[0] = req.pin;
    buf[1] = req.level;
    return 2U;
}

bool decodeGpioWritePayload(const uint8_t *buf, size_t len, GpioWriteRequest &req)
{
    if (!buf || len != 2U) {
        return false;
    }
    req.pin = buf[0];
    req.level = buf[1];
    return true;
}

size_t encodeGpioWriteResponsePayload(const GpioWriteResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 11U) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    buf[off++] = rsp.pin;
    buf[off++] = rsp.level;
    writeU64(buf, off, rsp.uptime_us);
    return off;
}

bool decodeGpioWriteResponsePayload(const uint8_t *buf, size_t len, GpioWriteResponse &rsp)
{
    if (!buf || len != 11U) {
        return false;
    }
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.pin = buf[off++];
    rsp.level = buf[off++];
    rsp.uptime_us = readU64(buf, off);
    return true;
}

size_t encodeQuadStartPayload(const QuadStartRequest &req, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 19U) {
        return 0;
    }
    size_t off = 0;
    writeU32(buf, off, req.edge_hz);
    buf[off++] = static_cast<uint8_t>(req.dir);
    writeU32(buf, off, req.edge_count);
    writeU32(buf, off, req.glitch_width_ns);
    writeU32(buf, off, req.glitch_every_n);
    buf[off++] = req.glitch_chan_mask;
    buf[off++] = req.target_id;
    return off;
}

bool decodeQuadStartPayload(const uint8_t *buf, size_t len, QuadStartRequest &req)
{
    if (!buf || len != 19U) {
        return false;
    }
    size_t off = 0;
    req.edge_hz = readU32(buf, off);
    req.dir = static_cast<int8_t>(buf[off++]);
    req.edge_count = readU32(buf, off);
    req.glitch_width_ns = readU32(buf, off);
    req.glitch_every_n = readU32(buf, off);
    req.glitch_chan_mask = buf[off++];
    req.target_id = buf[off++];
    return true;
}

size_t encodeQuadStartResponsePayload(const QuadStartResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 17U) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    writeU32(buf, off, rsp.actual_edge_hz);
    writeU32(buf, off, rsp.actual_glitch_ns);
    writeU64(buf, off, rsp.start_uptime_us);
    return off;
}

bool decodeQuadStartResponsePayload(const uint8_t *buf, size_t len, QuadStartResponse &rsp)
{
    if (!buf || len != 17U) {
        return false;
    }
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.actual_edge_hz = readU32(buf, off);
    rsp.actual_glitch_ns = readU32(buf, off);
    rsp.start_uptime_us = readU64(buf, off);
    return true;
}

size_t encodeQuadStopResponsePayload(const QuadStopResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 17U) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    writeU64(buf, off, rsp.edges_emitted);
    writeU32(buf, off, rsp.glitches_emitted);
    writeU32(buf, off, rsp.tx_underrun_count);
    return off;
}

bool decodeQuadStopResponsePayload(const uint8_t *buf, size_t len, QuadStopResponse &rsp)
{
    if (!buf || len != 17U) {
        return false;
    }
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.edges_emitted = readU64(buf, off);
    rsp.glitches_emitted = readU32(buf, off);
    rsp.tx_underrun_count = readU32(buf, off);
    return true;
}

size_t encodeQuadStatusResponsePayload(const QuadStatusResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 18U) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    buf[off++] = rsp.active;
    writeU64(buf, off, rsp.edges_emitted);
    writeU32(buf, off, rsp.glitches_emitted);
    writeU32(buf, off, rsp.tx_underrun_count);
    return off;
}

bool decodeQuadStatusResponsePayload(const uint8_t *buf, size_t len, QuadStatusResponse &rsp)
{
    if (!buf || len != 18U) {
        return false;
    }
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.active = buf[off++];
    rsp.edges_emitted = readU64(buf, off);
    rsp.glitches_emitted = readU32(buf, off);
    rsp.tx_underrun_count = readU32(buf, off);
    return true;
}

size_t encodeQuadGlitchPayload(const QuadGlitchRequest &req, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 12U) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = req.chan_mask;
    writeU32(buf, off, req.width_ns);
    writeU32(buf, off, req.gap_ns);
    writeU16(buf, off, req.count);
    buf[off++] = req.target_id;
    return off;
}

bool decodeQuadGlitchPayload(const uint8_t *buf, size_t len, QuadGlitchRequest &req)
{
    if (!buf || len != 12U) {
        return false;
    }
    size_t off = 0;
    req.chan_mask = buf[off++];
    req.width_ns = readU32(buf, off);
    req.gap_ns = readU32(buf, off);
    req.count = readU16(buf, off);
    req.target_id = buf[off++];
    return true;
}

size_t encodeQuadGlitchResponsePayload(const QuadGlitchResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 11U) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    writeU32(buf, off, rsp.actual_width_ns);
    writeU16(buf, off, rsp.emitted);
    writeU32(buf, off, rsp.tx_underrun_count);
    return off;
}

bool decodeQuadGlitchResponsePayload(const uint8_t *buf, size_t len, QuadGlitchResponse &rsp)
{
    if (!buf || len != 11U) {
        return false;
    }
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.actual_width_ns = readU32(buf, off);
    rsp.emitted = readU16(buf, off);
    rsp.tx_underrun_count = readU32(buf, off);
    return true;
}

size_t encodeCaptureStartPayload(const CaptureStartRequest &req, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 2U) {
        return 0;
    }
    buf[0] = req.chan_mask;
    buf[1] = req.flags;
    return 2U;
}

bool decodeCaptureStartPayload(const uint8_t *buf, size_t len, CaptureStartRequest &req)
{
    if (!buf || len != 2U) {
        return false;
    }
    req.chan_mask = buf[0];
    req.flags = buf[1];
    return true;
}

size_t encodeCaptureStartResponsePayload(const CaptureStartResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 11U) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    buf[off++] = rsp.active_mask;
    writeU64(buf, off, rsp.start_uptime_us);
    buf[off++] = rsp.initial_levels;
    return off;
}

bool decodeCaptureStartResponsePayload(const uint8_t *buf, size_t len, CaptureStartResponse &rsp)
{
    if (!buf || len != 11U) {
        return false;
    }
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.active_mask = buf[off++];
    rsp.start_uptime_us = readU64(buf, off);
    rsp.initial_levels = buf[off++];
    return true;
}

size_t encodeCaptureStopResponsePayload(const CaptureStopResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || rsp.count > kMaxActiveCaptureChannels) {
        return 0;
    }
    const size_t needed = 10U + static_cast<size_t>(rsp.count) * kChannelSummaryBytes;
    if (needed > cap || needed > kMaxPayload) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    writeU64(buf, off, rsp.stop_uptime_us);
    buf[off++] = rsp.count;
    for (size_t i = 0; i < rsp.count; ++i) {
        writeChannelSummary(rsp.channels[i], buf, off);
    }
    return off;
}

bool decodeCaptureStopResponsePayload(const uint8_t *buf, size_t len, CaptureStopResponse &rsp)
{
    if (!buf || len < 10U) {
        return false;
    }
    rsp = CaptureStopResponse{};
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.stop_uptime_us = readU64(buf, off);
    rsp.count = buf[off++];
    if (rsp.count > kMaxActiveCaptureChannels || off + static_cast<size_t>(rsp.count) * kChannelSummaryBytes != len) {
        return false;
    }
    for (size_t i = 0; i < rsp.count; ++i) {
        readChannelSummary(buf, off, rsp.channels[i]);
    }
    return true;
}

size_t encodeCaptureReadPayload(const CaptureReadRequest &req, uint8_t *buf, size_t cap)
{
    if (!buf || cap < 2U) {
        return 0;
    }
    buf[0] = req.chan_mask;
    buf[1] = req.reset_summary;
    return 2U;
}

bool decodeCaptureReadPayload(const uint8_t *buf, size_t len, CaptureReadRequest &req)
{
    if (!buf || len != 2U) {
        return false;
    }
    req.chan_mask = buf[0];
    req.reset_summary = buf[1];
    return true;
}

size_t encodeCaptureReadResponsePayload(const CaptureReadResponse &rsp, uint8_t *buf, size_t cap)
{
    if (!buf || rsp.count > kMaxActiveCaptureChannels) {
        return 0;
    }
    const size_t needed = 10U + static_cast<size_t>(rsp.count) * kChannelSummaryBytes;
    if (needed > cap || needed > kMaxPayload) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    writeU64(buf, off, rsp.uptime_us);
    buf[off++] = rsp.count;
    for (size_t i = 0; i < rsp.count; ++i) {
        writeChannelSummary(rsp.channels[i], buf, off);
    }
    return off;
}

bool decodeCaptureReadResponsePayload(const uint8_t *buf, size_t len, CaptureReadResponse &rsp)
{
    if (!buf || len < 10U) {
        return false;
    }
    rsp = CaptureReadResponse{};
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.uptime_us = readU64(buf, off);
    rsp.count = buf[off++];
    if (rsp.count > kMaxActiveCaptureChannels || off + static_cast<size_t>(rsp.count) * kChannelSummaryBytes != len) {
        return false;
    }
    for (size_t i = 0; i < rsp.count; ++i) {
        readChannelSummary(buf, off, rsp.channels[i]);
    }
    return true;
}

size_t encodeBulkEdgeStreamPayload(const BulkEdgeStreamPacket &pkt, uint8_t *buf, size_t cap)
{
    if (!buf || pkt.count > kMaxBulkEdgeWords || pkt.chan >= kMaxCaptureChannels ||
        (pkt.flags & ~BulkEdgeFinalFlush) != 0U || (pkt.base_tick & 0x7FFFFFFFULL) != 0U) {
        return 0;
    }
    const size_t needed = 16U + static_cast<size_t>(pkt.count) * 4U;
    if (needed > cap || needed > kMaxPayload) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = pkt.chan;
    buf[off++] = pkt.flags;
    writeU32(buf, off, pkt.dropped);
    writeU16(buf, off, pkt.count);
    writeU64(buf, off, pkt.base_tick);
    for (size_t i = 0; i < pkt.count; ++i) {
        writeU32(buf, off, pkt.raw_words[i]);
    }
    return off;
}

bool decodeBulkEdgeStreamPayload(const uint8_t *buf, size_t len, BulkEdgeStreamPacket &pkt)
{
    if (!buf || len < 16U) {
        return false;
    }
    pkt = BulkEdgeStreamPacket{};
    size_t off = 0;
    pkt.chan = buf[off++];
    pkt.flags = buf[off++];
    pkt.dropped = readU32(buf, off);
    pkt.count = readU16(buf, off);
    pkt.base_tick = readU64(buf, off);
    if (pkt.count > kMaxBulkEdgeWords || pkt.chan >= kMaxCaptureChannels ||
        (pkt.flags & ~BulkEdgeFinalFlush) != 0U || (pkt.base_tick & 0x7FFFFFFFULL) != 0U ||
        off + static_cast<size_t>(pkt.count) * 4U != len) {
        return false;
    }
    for (size_t i = 0; i < pkt.count; ++i) {
        pkt.raw_words[i] = readU32(buf, off);
    }
    return true;
}

} // namespace drivelink::fixture
