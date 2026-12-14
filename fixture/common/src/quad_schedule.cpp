#include "drivelink/fixture/quad_schedule.hpp"

namespace drivelink::fixture {
namespace {

uint32_t cyclesFromNs(uint32_t sys_clk_hz, uint32_t ns)
{
    const uint64_t raw = (static_cast<uint64_t>(ns) * sys_clk_hz + 500000000ULL) / 1000000000ULL;
    if (raw < 3ULL) {
        return 3U;
    }
    if (raw > 0x3FFFFFFFULL) {
        return 0x3FFFFFFFU;
    }
    return static_cast<uint32_t>(raw);
}

uint32_t nsFromCycles(uint32_t sys_clk_hz, uint32_t cycles)
{
    const uint64_t ns = (static_cast<uint64_t>(cycles) * 1000000000ULL + (sys_clk_hz / 2U)) / sys_clk_hz;
    return (ns > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : static_cast<uint32_t>(ns);
}

} // namespace

QuadTiming computeQuadTiming(uint32_t sys_clk_hz,
                             uint32_t edge_hz,
                             uint32_t glitch_width_ns,
                             uint32_t glitch_every_n,
                             uint8_t glitch_chan_mask)
{
    QuadTiming out{};
    if (sys_clk_hz == 0U || edge_hz < kMinQuadEdgeHz || edge_hz > kMaxQuadEdgeHz) {
        return out;
    }

    uint64_t cycles64 = (static_cast<uint64_t>(sys_clk_hz) + (edge_hz / 2U)) / edge_hz;
    if (cycles64 < 3ULL) {
        cycles64 = 3ULL;
    }
    if (cycles64 > 0x3FFFFFFFULL) {
        return out;
    }
    const uint32_t state_cycles = static_cast<uint32_t>(cycles64);
    const uint32_t actual_hz = static_cast<uint32_t>((static_cast<uint64_t>(sys_clk_hz) + (state_cycles / 2U)) / state_cycles);

    if (glitch_width_ns == 0U && glitch_every_n == 0U && glitch_chan_mask == 0U) {
        out.valid = true;
        out.state_cycles = state_cycles;
        out.actual_edge_hz = actual_hz;
        return out;
    }

    if (glitch_width_ns < kMinGlitchWidthNs || glitch_width_ns > kMaxGlitchWidthNs ||
        glitch_every_n == 0U || glitch_chan_mask == 0U || (glitch_chan_mask & ~0x03U) != 0U) {
        return out;
    }

    const uint32_t glitch_cycles = cyclesFromNs(sys_clk_hz, glitch_width_ns);
    // Need >= 3 cycles before and >= 3 cycles after the transient bounce inside one state.
    if (state_cycles < glitch_cycles + 6U) {
        return out;
    }

    out.valid = true;
    out.state_cycles = state_cycles;
    out.actual_edge_hz = actual_hz;
    out.glitch_cycles = glitch_cycles;
    out.actual_glitch_ns = nsFromCycles(sys_clk_hz, glitch_cycles);
    return out;
}

uint8_t QuadStepGenerator::nextState(uint8_t current, int8_t dir)
{
    static constexpr std::array<uint8_t, 4> kFwd = {1U, 3U, 0U, 2U}; // 00->01->11->10->00
    static constexpr std::array<uint8_t, 4> kRev = {2U, 0U, 3U, 1U}; // 00->10->11->01->00
    const uint8_t idx = current & 0x03U;
    return (dir > 0) ? kFwd[idx] : kRev[idx];
}

bool QuadStepGenerator::configure(uint32_t sys_clk_hz, const QuadStartRequest &req)
{
    if (req.dir != 1 && req.dir != -1) {
        return false;
    }
    const QuadTiming t = computeQuadTiming(
        sys_clk_hz, req.edge_hz, req.glitch_width_ns, req.glitch_every_n, req.glitch_chan_mask);
    if (!t.valid) {
        return false;
    }
    m_timing = t;
    m_dir = req.dir;
    m_state = 0U;
    m_finite = (req.edge_count > 0U);
    m_edges_remaining = req.edge_count;
    m_glitch_every_n = req.glitch_every_n;
    m_glitch_chan_mask = req.glitch_chan_mask;
    m_edges_scheduled = 0U;
    m_glitches_scheduled = 0U;
    m_burst_mode = false;
    m_burst_remaining = 0U;
    m_pending_idx = 0U;
    m_pending_len = 0U;
    return true;
}

bool QuadStepGenerator::configureGlitchBurst(uint32_t sys_clk_hz, const QuadGlitchRequest &req)
{
    const GlitchBurstTiming bt = computeGlitchBurstTiming(sys_clk_hz, req);
    if (!bt.valid) {
        return false;
    }
    m_timing = QuadTiming{true, bt.gap_cycles, 0U, bt.pulse_cycles, bt.actual_width_ns};
    m_dir = 1;
    m_state = 0U;
    m_finite = true;
    m_edges_remaining = 0U;
    m_glitch_every_n = 0U;
    m_glitch_chan_mask = req.chan_mask;
    m_edges_scheduled = 0U;
    m_glitches_scheduled = 0U;
    m_burst_mode = true;
    m_burst_remaining = req.count;
    m_burst_pulse_word = encodeQuadWord(req.chan_mask & 0x03U, bt.pulse_cycles);
    m_burst_gap_word = encodeQuadWord(0x00U, bt.gap_cycles);
    m_pending_idx = 0U;
    m_pending_len = 0U;
    return true;
}

bool QuadStepGenerator::fillContinuousRing(std::array<uint32_t, 4> &ring) const
{
    if (!m_timing.valid || !isContinuousSteady()) {
        return false;
    }
    uint8_t st = 0U;
    for (size_t i = 0; i < 4U; ++i) {
        st = nextState(st, m_dir);
        ring[i] = encodeQuadWord(st, m_timing.state_cycles);
    }
    return true;
}

size_t QuadStepGenerator::fill(uint32_t *out, size_t cap)
{
    if (!m_timing.valid || !out || cap == 0U) {
        return 0U;
    }
    size_t written = 0U;
    while (written < cap) {
        if (m_pending_idx < m_pending_len) {
            out[written++] = m_pending[m_pending_idx++];
            continue;
        }
        m_pending_idx = 0U;
        m_pending_len = 0U;

        if (m_burst_mode) {
            if (m_burst_remaining == 0U) {
                break;
            }
            --m_burst_remaining;
            ++m_glitches_scheduled;
            out[written++] = m_burst_pulse_word;
            m_pending[0] = m_burst_gap_word;
            m_pending_len = 1U;
            continue;
        }

        if (m_finite && m_edges_remaining == 0U) {
            break;
        }

        m_state = nextState(m_state, m_dir);
        ++m_edges_scheduled;
        if (m_finite) {
            --m_edges_remaining;
        }

        const bool inject_glitch =
            (m_glitch_every_n > 0U) && ((m_edges_scheduled % m_glitch_every_n) == 0U);
        if (!inject_glitch) {
            out[written++] = encodeQuadWord(m_state, m_timing.state_cycles);
        } else {
            const uint32_t remain = m_timing.state_cycles - m_timing.glitch_cycles;
            const uint32_t pre = remain / 2U;
            const uint32_t post = remain - pre;
            const uint8_t glitched_state = static_cast<uint8_t>(m_state ^ (m_glitch_chan_mask & 0x03U));
            m_pending[0] = encodeQuadWord(m_state, pre);
            m_pending[1] = encodeQuadWord(glitched_state, m_timing.glitch_cycles);
            m_pending[2] = encodeQuadWord(m_state, post);
            m_pending_len = 3U;
            ++m_glitches_scheduled;
        }
    }
    return written;
}

GlitchBurstTiming computeGlitchBurstTiming(uint32_t sys_clk_hz, const QuadGlitchRequest &req)
{
    GlitchBurstTiming out{};
    if (sys_clk_hz == 0U || req.chan_mask == 0U || (req.chan_mask & ~0x03U) != 0U ||
        req.width_ns < kMinGlitchWidthNs || req.width_ns > kMaxGlitchWidthNs ||
        req.gap_ns < kMinGlitchGapNs || req.gap_ns > kMaxGlitchGapNs ||
        req.count == 0U || req.count > kMaxGlitchCount) {
        return out;
    }
    out.valid = true;
    out.pulse_cycles = cyclesFromNs(sys_clk_hz, req.width_ns);
    out.gap_cycles = cyclesFromNs(sys_clk_hz, req.gap_ns);
    out.actual_width_ns = nsFromCycles(sys_clk_hz, out.pulse_cycles);
    return out;
}

} // namespace drivelink::fixture
