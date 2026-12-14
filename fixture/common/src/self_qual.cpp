#include "drivelink/fixture/self_qual.hpp"

namespace drivelink::fixture {
namespace {

uint64_t absDiffU64(uint64_t a, uint64_t b)
{
    return (a >= b) ? (a - b) : (b - a);
}

} // namespace

PwmQualResult evaluatePwmCheck(uint32_t capture_tick_hz,
                               uint32_t target_hz,
                               uint32_t target_duty_ppm,
                               uint32_t measured_period_ticks,
                               uint32_t measured_high_ticks,
                               uint32_t edges,
                               uint32_t max_high_err_ticks)
{
    PwmQualResult out{};
    out.target_hz = target_hz;
    out.target_duty_ppm = target_duty_ppm;
    out.measured_period_ticks = measured_period_ticks;
    out.measured_high_ticks = measured_high_ticks;
    out.edges = edges;

    if (capture_tick_hz == 0 || target_hz == 0 || target_duty_ppm > 1000000U ||
        edges < 2U || measured_period_ticks == 0 || measured_high_ticks > measured_period_ticks) {
        out.pass = 0;
        return out;
    }

    const uint64_t expected_period = static_cast<uint64_t>(capture_tick_hz) / target_hz;
    if (expected_period == 0) {
        out.pass = 0;
        return out;
    }

    // Period tolerance: max(2 ticks, 0.5% of expected period).
    uint64_t period_tol = (expected_period * 5ULL) / 1000ULL;
    if (period_tol < 2ULL) {
        period_tol = 2ULL;
    }
    if (absDiffU64(measured_period_ticks, expected_period) > period_tol) {
        out.pass = 0;
        return out;
    }

    // Duty tolerance: 1.0% (10,000 ppm).
    const uint64_t measured_duty_ppm =
        (static_cast<uint64_t>(measured_high_ticks) * 1000000ULL) / measured_period_ticks;
    if (absDiffU64(measured_duty_ppm, target_duty_ppm) > 10000ULL) {
        out.pass = 0;
        return out;
    }

    if (max_high_err_ticks > 0U) {
        const uint64_t expected_high = (expected_period * target_duty_ppm) / 1000000ULL;
        if (absDiffU64(measured_high_ticks, expected_high) > max_high_err_ticks) {
            out.pass = 0;
            return out;
        }
    }

    out.pass = 1;
    return out;
}

QuadQualResult evaluateQuadCheck(uint32_t capture_tick_hz,
                                 uint32_t target_edge_hz,
                                 int8_t expected_dir,
                                 uint32_t measured_edges,
                                 uint32_t period_ticks,
                                 uint32_t phase_ticks,
                                 int8_t measured_dir,
                                 uint32_t tx_underruns)
{
    QuadQualResult out{};
    out.target_edge_hz = target_edge_hz;
    out.measured_edges = measured_edges;
    out.period_ticks = period_ticks;
    out.phase_ticks = phase_ticks;
    out.direction = measured_dir;

    if (tx_underruns != 0U || capture_tick_hz == 0 || target_edge_hz == 0 ||
        (expected_dir != 1 && expected_dir != -1) ||
        measured_edges < 4U || period_ticks == 0 || measured_dir != expected_dir ||
        phase_ticks > period_ticks) {
        out.pass = 0;
        return out;
    }

    // Full 4-state cycle has 4 edges, so expected cycle ticks = 4 * capture_tick_hz / target_edge_hz.
    const uint64_t expected_cycle = (static_cast<uint64_t>(capture_tick_hz) * 4ULL) / target_edge_hz;
    if (expected_cycle == 0) {
        out.pass = 0;
        return out;
    }

    // Cycle period tolerance: max(4 ticks, 1.0% of expected cycle).
    uint64_t period_tol = expected_cycle / 100ULL;
    if (period_tol < 4ULL) {
        period_tol = 4ULL;
    }
    if (absDiffU64(period_ticks, expected_cycle) > period_tol) {
        out.pass = 0;
        return out;
    }

    // Quadrature phase tolerance: 90 deg +/- 15 deg -> 0.25 +/- 0.042 of full cycle.
    const uint64_t lhs = static_cast<uint64_t>(phase_ticks) * 1000ULL;
    const uint64_t rhs = static_cast<uint64_t>(period_ticks) * 250ULL;
    const uint64_t phase_tol = static_cast<uint64_t>(period_ticks) * 42ULL + 2000ULL;
    if (absDiffU64(lhs, rhs) > phase_tol) {
        out.pass = 0;
        return out;
    }

    out.pass = 1;
    return out;
}

bool evaluateClkSysCheck(uint32_t capture_tick_hz,
                         uint32_t window_us,
                         uint32_t measured_ticks,
                         uint32_t &expected_ticks_out)
{
    if (capture_tick_hz == 0U || window_us < 1000U) {
        expected_ticks_out = 0U;
        return false;
    }
    const uint64_t expected = (static_cast<uint64_t>(capture_tick_hz) * window_us) / 1000000ULL;
    if (expected == 0ULL || expected > 0xFFFFFFFFULL) {
        expected_ticks_out = 0U;
        return false;
    }
    expected_ticks_out = static_cast<uint32_t>(expected);
    uint64_t tol = (expected * 5ULL) / 1000ULL;
    if (tol < 2ULL) {
        tol = 2ULL;
    }
    return absDiffU64(measured_ticks, expected) <= tol;
}

bool runGp0Handoff(LoopPinOps &ops)
{
    ops.disablePwm();
    ops.releaseLoopPins();
    if (ops.isPwmSliceEnabled()) {
        return false;
    }
    if (!ops.isGp0SioInput()) {
        return false;
    }
    if (!ops.isLoopRxQuiescent()) {
        return false;
    }
    return true;
}

} // namespace drivelink::fixture
