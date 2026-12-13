#pragma once

#include "drivelink/fixture/protocol.hpp"

#include <cstdint>

namespace drivelink::fixture {

/// Evaluate one PWM self-qualification measurement against v1 tolerances:
/// - edges >= 2 and non-zero period
/// - period error <= max(2 ticks, 0.5% of expected period)
/// - duty error <= 1.5% (15,000 ppm)
PwmQualResult evaluatePwmCheck(uint32_t sys_clk_hz,
                               uint32_t target_hz,
                               uint32_t target_duty_ppm,
                               uint32_t measured_period_ticks,
                               uint32_t measured_high_ticks,
                               uint32_t edges);

/// Evaluate one quadrature self-qualification measurement against v1 tolerances:
/// - edges >= 4 and non-zero period
/// - direction == expected_dir (+1 or -1)
/// - full-cycle period within max(4 ticks, 1.0% of expected cycle ticks)
/// - A/B phase offset within 90 deg +/- 15 deg (0.25 +/- 0.042 of cycle)
QuadQualResult evaluateQuadCheck(uint32_t sys_clk_hz,
                                 uint32_t target_edge_hz,
                                 int8_t expected_dir,
                                 uint32_t measured_edges,
                                 uint32_t period_ticks,
                                 uint32_t phase_ticks,
                                 int8_t measured_dir);

} // namespace drivelink::fixture
