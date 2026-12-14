#pragma once

#include "drivelink/fixture/protocol.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace drivelink::fixture {

/// Encode one `quad_out` PIO word: bits [1:0] = AB state, bits [31:2] = hold_ticks.
/// `total_cycles` must be >= 3; PIO executes `(hold_ticks + 3)` sys_clk cycles.
constexpr uint32_t encodeQuadWord(uint8_t ab_state, uint32_t total_cycles)
{
    const uint32_t clamped = (total_cycles < 3U) ? 3U : total_cycles;
    uint32_t hold = clamped - 3U;
    if (hold > 0x3FFFFFFFU) {
        hold = 0x3FFFFFFFU;
    }
    return static_cast<uint32_t>(ab_state & 0x03U) | (hold << 2U);
}

struct QuadTiming {
    bool valid = false;
    uint32_t state_cycles = 0;
    uint32_t actual_edge_hz = 0;
    uint32_t glitch_cycles = 0;
    uint32_t actual_glitch_ns = 0;
};

QuadTiming computeQuadTiming(uint32_t sys_clk_hz,
                             uint32_t edge_hz,
                             uint32_t glitch_width_ns,
                             uint32_t glitch_every_n,
                             uint8_t glitch_chan_mask);

/// Zero-allocation quadrature + glitch PIO word generator.
class QuadStepGenerator {
public:
    bool configure(uint32_t sys_clk_hz, const QuadStartRequest &req);
    bool configureGlitchBurst(uint32_t sys_clk_hz, const QuadGlitchRequest &req);

    /// Fill `out` with up to `cap` PIO words. Returns number of words written.
    size_t fill(uint32_t *out, size_t cap);

    /// Populate a 4-word repeating circular ring for steady continuous streaming (no finite limit, no glitches).
    bool fillContinuousRing(std::array<uint32_t, 4> &ring) const;

    bool isDone() const
    {
        if (m_burst_mode) {
            return m_burst_remaining == 0U && m_pending_idx == m_pending_len;
        }
        return m_finite && m_edges_remaining == 0 && m_pending_idx == m_pending_len;
    }
    bool isContinuousSteady() const { return !m_burst_mode && !m_finite && m_glitch_every_n == 0; }
    uint64_t edgesScheduled() const { return m_edges_scheduled; }
    uint32_t glitchesScheduled() const { return m_glitches_scheduled; }
    const QuadTiming &timing() const { return m_timing; }

private:
    static uint8_t nextState(uint8_t current, int8_t dir);

    QuadTiming m_timing{};
    int8_t m_dir = 1;
    uint8_t m_state = 0;
    bool m_finite = false;
    uint32_t m_edges_remaining = 0;
    uint32_t m_glitch_every_n = 0;
    uint8_t m_glitch_chan_mask = 0;
    uint64_t m_edges_scheduled = 0;
    uint32_t m_glitches_scheduled = 0;
    bool m_burst_mode = false;
    uint16_t m_burst_remaining = 0;
    uint32_t m_burst_pulse_word = 0;
    uint32_t m_burst_gap_word = 0;
    std::array<uint32_t, 3> m_pending{};
    size_t m_pending_idx = 0;
    size_t m_pending_len = 0;
};

struct GlitchBurstTiming {
    bool valid = false;
    uint32_t pulse_cycles = 0;
    uint32_t gap_cycles = 0;
    uint32_t actual_width_ns = 0;
};

GlitchBurstTiming computeGlitchBurstTiming(uint32_t sys_clk_hz, const QuadGlitchRequest &req);

} // namespace drivelink::fixture
