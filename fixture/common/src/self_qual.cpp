#include "drivelink/fixture/self_qual.hpp"

namespace drivelink::fixture {
namespace {

uint64_t absDiffU64(uint64_t a, uint64_t b)
{
    return (a >= b) ? (a - b) : (b - a);
}

} // namespace

PwmQualResult evaluatePwmCheck(uint32_t sys_clk_hz,
                               uint32_t target_hz,
                               uint32_t target_duty_ppm,
                               uint32_t measured_period_ticks,
                               uint32_t measured_high_ticks,
                               uint32_t edges)
{
    PwmQualResult out{};
    out.target_hz = target_hz;
    out.target_duty_ppm = target_duty_ppm;
    out.measured_period_ticks = measured_period_ticks;
    out.measured_high_ticks = measured_high_ticks;
    out.edges = edges;

    if (sys_clk_hz == 0 || target_hz == 0 || target_duty_ppm > 1000000U ||
        edges < 2U || measured_period_ticks == 0 || measured_high_ticks > measured_period_ticks) {
        out.pass = 0;
        return out;
    }

    const uint64_t expected_period = static_cast<uint64_t>(sys_clk_hz) / target_hz;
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

    // Duty tolerance: 1.5% (15,000 ppm).
    const uint64_t measured_duty_ppm =
        (static_cast<uint64_t>(measured_high_ticks) * 1000000ULL) / measured_period_ticks;
    if (absDiffU64(measured_duty_ppm, target_duty_ppm) > 15000ULL) {
        out.pass = 0;
        return out;
    }

    out.pass = 1;
    return out;
}

QuadQualResult evaluateQuadCheck(uint32_t sys_clk_hz,
                                 uint32_t target_edge_hz,
                                 int8_t expected_dir,
                                 uint32_t measured_edges,
                                 uint32_t period_ticks,
                                 uint32_t phase_ticks,
                                 int8_t measured_dir)
{
    QuadQualResult out{};
    out.target_edge_hz = target_edge_hz;
    out.measured_edges = measured_edges;
    out.period_ticks = period_ticks;
    out.phase_ticks = phase_ticks;
    out.direction = measured_dir;

    if (sys_clk_hz == 0 || target_edge_hz == 0 || (expected_dir != 1 && expected_dir != -1) ||
        measured_edges < 4U || period_ticks == 0 || measured_dir != expected_dir ||
        phase_ticks > period_ticks) {
        out.pass = 0;
        return out;
    }

    // Full 4-state cycle has 4 edges, so expected cycle ticks = 4 * sys_clk_hz / target_edge_hz.
    const uint64_t expected_cycle = (static_cast<uint64_t>(sys_clk_hz) * 4ULL) / target_edge_hz;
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
    // Check |phase_ticks * 1000 - period_ticks * 250| <= period_ticks * 42 (+ 2 ticks rounding slack).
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

} // namespace drivelink::fixture
