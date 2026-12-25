#include "drivelink/fixture/codec.hpp"

#include "drivelink/fixture/cobs.hpp"
#include "drivelink/fixture/crc16.hpp"

#include <array>
#include <cstring>

namespace drivelink::fixture {
namespace {

void writeU16(uint8_t *dst, size_t &off, uint16_t v)
{
    dst[off++] = static_cast<uint8_t>(v & 0xFFU);
    dst[off++] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
}

uint16_t readU16(const uint8_t *src, size_t &off)
{
    const uint16_t v = static_cast<uint16_t>(src[off]) |
                       (static_cast<uint16_t>(src[off + 1]) << 8U);
    off += 2;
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

} // namespace drivelink::fixture
