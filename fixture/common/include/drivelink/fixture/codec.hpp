#pragma once

#include "drivelink/fixture/protocol.hpp"

#include <cstddef>
#include <cstdint>

namespace drivelink::fixture {

/// A checked frame. payload.hpp encodes and decodes the payloads.
struct DecodedFrame {
    uint8_t msg_type = 0;
    uint16_t seq = 0;
    uint8_t flags = 0;
    const uint8_t *payload = nullptr;
    size_t payload_len = 0;
};

/// Encode a complete COBS-framed packet (including trailing 0x00 delimiter) into `out`.
/// @return Total wire bytes written, or 0 on invalid arguments / insufficient capacity.
size_t encodeFrame(uint8_t msg_type,
                   uint16_t seq,
                   uint8_t flags,
                   const uint8_t *payload,
                   size_t payload_len,
                   uint8_t *out,
                   size_t out_cap);

/// Decode one COBS-encoded frame (without trailing 0x00 delimiter).
/// `scratch` receives the COBS-decoded bytes and backs `out.payload`.
bool decodeFrame(const uint8_t *encoded,
                 size_t encoded_len,
                 uint8_t *scratch,
                 size_t scratch_cap,
                 DecodedFrame &out);

/// Encode a 1-byte status-only response (or error response for any opcode).
size_t encodeStatusResponse(uint8_t rsp_type, uint16_t seq, Status status, uint8_t *out, size_t out_cap);

} // namespace drivelink::fixture
