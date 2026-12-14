#pragma once

#include "drivelink/fixture/protocol.hpp"

#include <cstdint>

namespace drivelink::fixture::hw {

void quadInit();
void quadPoll();

QuadStartResponse quadStartExecute(uint32_t sys_clk_hz, const QuadStartRequest &req);
QuadStopResponse quadStopExecute();
QuadStatusResponse quadStatusExecute();
QuadGlitchResponse quadGlitchExecute(uint32_t sys_clk_hz, const QuadGlitchRequest &req, bool (*poll_fn)());

/// Immediately stop quadrature PIO/DMA and return GP9/GP10 to Hi-Z inputs.
void quadForceStop();

/// Internal helper used by SELF_QUAL to drive quad_out on GP0/GP1.
bool selfQualQuadStart(uint32_t sys_clk_hz, uint32_t edge_hz, int8_t dir);
uint32_t selfQualQuadUnderruns();
void selfQualQuadStop();

} // namespace drivelink::fixture::hw
