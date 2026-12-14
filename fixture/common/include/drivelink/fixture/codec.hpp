#pragma once

#include "drivelink/fixture/protocol.hpp"

#include <cstddef>
#include <cstdint>

namespace drivelink::fixture {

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

size_t encodeHelloPayload(const HelloResponse &rsp, uint8_t *buf, size_t cap);
bool decodeHelloPayload(const uint8_t *buf, size_t len, HelloResponse &rsp);

size_t encodeResetTargetPayload(const ResetTargetRequest &req, uint8_t *buf, size_t cap);
bool decodeResetTargetPayload(const uint8_t *buf, size_t len, ResetTargetRequest &req);

size_t encodeResetTargetResponsePayload(const ResetTargetResponse &rsp, uint8_t *buf, size_t cap);
bool decodeResetTargetResponsePayload(const uint8_t *buf, size_t len, ResetTargetResponse &rsp);

size_t encodeSelfQualPayload(const SelfQualResponse &rsp, uint8_t *buf, size_t cap);
bool decodeSelfQualPayload(const uint8_t *buf, size_t len, SelfQualResponse &rsp);

size_t encodeRebootToBootselPayload(uint32_t magic, uint8_t *buf, size_t cap);
bool decodeRebootToBootselPayload(const uint8_t *buf, size_t len, uint32_t &magic);

size_t encodeGetClockResponsePayload(const GetClockResponse &rsp, uint8_t *buf, size_t cap);
bool decodeGetClockResponsePayload(const uint8_t *buf, size_t len, GetClockResponse &rsp);

size_t encodeGpioConfigPayload(const GpioConfigRequest &req, uint8_t *buf, size_t cap);
bool decodeGpioConfigPayload(const uint8_t *buf, size_t len, GpioConfigRequest &req);
size_t encodeGpioConfigResponsePayload(const GpioConfigResponse &rsp, uint8_t *buf, size_t cap);
bool decodeGpioConfigResponsePayload(const uint8_t *buf, size_t len, GpioConfigResponse &rsp);

size_t encodeGpioReadPayload(const GpioReadRequest &req, uint8_t *buf, size_t cap);
bool decodeGpioReadPayload(const uint8_t *buf, size_t len, GpioReadRequest &req);
size_t encodeGpioReadResponsePayload(const GpioReadResponse &rsp, uint8_t *buf, size_t cap);
bool decodeGpioReadResponsePayload(const uint8_t *buf, size_t len, GpioReadResponse &rsp);

size_t encodeGpioWritePayload(const GpioWriteRequest &req, uint8_t *buf, size_t cap);
bool decodeGpioWritePayload(const uint8_t *buf, size_t len, GpioWriteRequest &req);
size_t encodeGpioWriteResponsePayload(const GpioWriteResponse &rsp, uint8_t *buf, size_t cap);
bool decodeGpioWriteResponsePayload(const uint8_t *buf, size_t len, GpioWriteResponse &rsp);

size_t encodeQuadStartPayload(const QuadStartRequest &req, uint8_t *buf, size_t cap);
bool decodeQuadStartPayload(const uint8_t *buf, size_t len, QuadStartRequest &req);
size_t encodeQuadStartResponsePayload(const QuadStartResponse &rsp, uint8_t *buf, size_t cap);
bool decodeQuadStartResponsePayload(const uint8_t *buf, size_t len, QuadStartResponse &rsp);

size_t encodeQuadStopResponsePayload(const QuadStopResponse &rsp, uint8_t *buf, size_t cap);
bool decodeQuadStopResponsePayload(const uint8_t *buf, size_t len, QuadStopResponse &rsp);

size_t encodeQuadStatusResponsePayload(const QuadStatusResponse &rsp, uint8_t *buf, size_t cap);
bool decodeQuadStatusResponsePayload(const uint8_t *buf, size_t len, QuadStatusResponse &rsp);

size_t encodeQuadGlitchPayload(const QuadGlitchRequest &req, uint8_t *buf, size_t cap);
bool decodeQuadGlitchPayload(const uint8_t *buf, size_t len, QuadGlitchRequest &req);
size_t encodeQuadGlitchResponsePayload(const QuadGlitchResponse &rsp, uint8_t *buf, size_t cap);
bool decodeQuadGlitchResponsePayload(const uint8_t *buf, size_t len, QuadGlitchResponse &rsp);

size_t encodeCaptureStartPayload(const CaptureStartRequest &req, uint8_t *buf, size_t cap);
bool decodeCaptureStartPayload(const uint8_t *buf, size_t len, CaptureStartRequest &req);
size_t encodeCaptureStartResponsePayload(const CaptureStartResponse &rsp, uint8_t *buf, size_t cap);
bool decodeCaptureStartResponsePayload(const uint8_t *buf, size_t len, CaptureStartResponse &rsp);

size_t encodeCaptureStopResponsePayload(const CaptureStopResponse &rsp, uint8_t *buf, size_t cap);
bool decodeCaptureStopResponsePayload(const uint8_t *buf, size_t len, CaptureStopResponse &rsp);

size_t encodeCaptureReadPayload(const CaptureReadRequest &req, uint8_t *buf, size_t cap);
bool decodeCaptureReadPayload(const uint8_t *buf, size_t len, CaptureReadRequest &req);
size_t encodeCaptureReadResponsePayload(const CaptureReadResponse &rsp, uint8_t *buf, size_t cap);
bool decodeCaptureReadResponsePayload(const uint8_t *buf, size_t len, CaptureReadResponse &rsp);

size_t encodeBulkEdgeStreamPayload(const BulkEdgeStreamPacket &pkt, uint8_t *buf, size_t cap);
bool decodeBulkEdgeStreamPayload(const uint8_t *buf, size_t len, BulkEdgeStreamPacket &pkt);

} // namespace drivelink::fixture
