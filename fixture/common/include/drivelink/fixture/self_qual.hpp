#pragma once

#include "drivelink/fixture/protocol.hpp"

#include <cstdint>

namespace drivelink::fixture {

/// Evaluate one PWM self-qualification measurement against v2 tolerances (in capture_tick_hz):
/// - edges >= 2 and non-zero period
/// - period error <= max(2 ticks, 0.5% of expected period)
/// - duty error <= 1.0% (10,000 ppm)
/// - if max_high_err_ticks > 0, |measured_high_ticks - expected_high_ticks| <= max_high_err_ticks
PwmQualResult evaluatePwmCheck(uint32_t capture_tick_hz,
                               uint32_t target_hz,
                               uint32_t target_duty_ppm,
                               uint32_t measured_period_ticks,
                               uint32_t measured_high_ticks,
                               uint32_t edges,
                               uint32_t max_high_err_ticks = 0);

/// Evaluate one quadrature self-qualification measurement against v2 tolerances (in capture_tick_hz):
/// - tx_underruns == 0, edges >= 4, and non-zero period
/// - direction == expected_dir (+1 or -1)
/// - full-cycle period within max(4 ticks, 1.0% of expected cycle ticks)
/// - A/B phase offset within 90 deg +/- 15 deg (0.25 +/- 0.042 of cycle)
QuadQualResult evaluateQuadCheck(uint32_t capture_tick_hz,
                                 uint32_t target_edge_hz,
                                 int8_t expected_dir,
                                 uint32_t measured_edges,
                                 uint32_t period_ticks,
                                 uint32_t phase_ticks,
                                 int8_t measured_dir,
                                 uint32_t tx_underruns = 0);

/// Evaluate the 10 ms XOSC-vs-capture-counter clock check.
/// expected_ticks = (uint64_t(capture_tick_hz) * window_us) / 1,000,000.
/// Passes iff window_us >= 1000 and error <= max(2 ticks, 0.5% of expected_ticks).
bool evaluateClkSysCheck(uint32_t capture_tick_hz,
                         uint32_t window_us,
                         uint32_t measured_ticks,
                         uint32_t &expected_ticks_out);

/// Abstract hardware operations for the GP0 handoff between PWM and quadrature in SELF_QUAL.
class LoopPinOps {
public:
    virtual ~LoopPinOps() = default;
    virtual void disablePwm() = 0;
    virtual void releaseLoopPins() = 0;
    virtual bool isPwmSliceEnabled() const = 0;
    virtual bool isGp0SioInput() const = 0;
    virtual bool isLoopRxQuiescent() const = 0;
};

/// Execute and verify the safe GP0 handoff before quadrature starts.
/// Returns true only if PWM slice is disabled, GP0 is GPIO_FUNC_SIO input, and GP2 is quiescent.
bool runGp0Handoff(LoopPinOps &ops);

} // namespace drivelink::fixture
