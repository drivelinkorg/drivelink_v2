#pragma once

#include "drivelink/fixture/capture_reduce.hpp"
#include "drivelink/fixture/protocol.hpp"

#include <cstddef>
#include <cstdint>

namespace drivelink::fixture::hw {

using BulkEdgeEmitFn = bool (*)(const BulkEdgeStreamPacket &pkt, void *ctx);

void captureInit();
bool captureIsActive();

CaptureStartResponse captureStartExecute(const CaptureStartRequest &req);
CaptureStopResponse captureStopExecute(BulkEdgeEmitFn emit_fn, void *emit_ctx);
CaptureReadResponse captureReadExecute(const CaptureReadRequest &req, BulkEdgeEmitFn emit_fn, void *emit_ctx);

/// Drain DMA rings, update ChannelSummary reducers, and optionally emit 0x81 bulk frames.
void capturePoll(BulkEdgeEmitFn emit_fn, void *emit_ctx);

/// Stop capture without blocking on USB (e.g., disconnect / BOOTSEL teardown).
void captureForceStop();

/// Internal helper used by SELF_QUAL to run the production `pio0` capture engine on GP2/GP3.
struct SelfQualCaptureSession {
    uint8_t active_mask = 0;
};

bool selfQualCaptureStart(const uint8_t *pins, uint8_t count, SelfQualCaptureSession &session);
void selfQualCaptureDrain(SelfQualCaptureSession &session,
                          uint8_t chan_idx,
                          DecodedEdge *edges_out,
                          size_t &edges_count,
                          size_t edges_cap);
ChannelSummary selfQualCaptureSummary(uint8_t chan_idx);
uint32_t selfQualCaptureHighCount(uint8_t chan_idx);
void selfQualCaptureStop(SelfQualCaptureSession &session);

} // namespace drivelink::fixture::hw
