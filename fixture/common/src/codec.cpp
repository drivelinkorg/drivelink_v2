#include "drivelink/fixture/codec.hpp"

#include "drivelink/fixture/cobs.hpp"
#include "drivelink/fixture/crc16.hpp"

#include <cstring>

namespace drivelink::fixture {
namespace {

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
    const size_t needed = 1U + 2U + 4U + 4U + kBoardIdLen + 1U + rsp.fw_ver_len + 1U +
                          static_cast<size_t>(rsp.channel_count) * 4U;
    if (needed > cap || needed > kMaxPayload) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    writeU16(buf, off, rsp.proto_ver);
    writeU32(buf, off, rsp.sys_clk_hz);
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
    const size_t min_len = 1U + 2U + 4U + 4U + kBoardIdLen + 1U + 1U;
    if (!buf || len < min_len) {
        return false;
    }
    rsp = HelloResponse{};
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.proto_ver = readU16(buf, off);
    rsp.sys_clk_hz = readU32(buf, off);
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
    const size_t needed = 1U + 1U + 1U + static_cast<size_t>(rsp.pwm_count) * 21U +
                          1U + static_cast<size_t>(rsp.quad_count) * 18U;
    if (needed > cap || needed > kMaxPayload) {
        return 0;
    }
    size_t off = 0;
    buf[off++] = static_cast<uint8_t>(rsp.status);
    buf[off++] = rsp.overall_pass;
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
    if (!buf || len < 4U) {
        return false;
    }
    rsp = SelfQualResponse{};
    size_t off = 0;
    rsp.status = static_cast<Status>(buf[off++]);
    rsp.overall_pass = buf[off++];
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

} // namespace drivelink::fixture
