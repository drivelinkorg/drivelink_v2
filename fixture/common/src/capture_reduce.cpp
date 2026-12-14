#include "drivelink/fixture/capture_reduce.hpp"

namespace drivelink::fixture {

void CaptureReducer::reset(uint8_t chan, uint8_t initial_level)
{
    const uint8_t lvl = (initial_level != 0U) ? 1U : 0U;
    m_summary = ChannelSummary{};
    m_summary.chan = chan;
    m_summary.initial_level = lvl;
    m_summary.final_level = lvl;
    m_epoch = 0;
    m_prev_tick31 = 0;
    m_have_prev_tick = false;
    m_last_rise_tick = 0;
    m_have_rise = false;
    m_high_open = false;
    m_high_count = 0;
}

DecodedEdge CaptureReducer::feedPioWord(uint32_t pio_word)
{
    return feedTick31(rawWordLevel(pio_word), rawWordToTick31(pio_word));
}

DecodedEdge CaptureReducer::feedTick31(uint8_t level, uint32_t tick31)
{
    const uint8_t lvl = (level != 0U) ? 1U : 0U;
    const uint32_t t31 = tick31 & 0x7FFFFFFFU;
    if (m_have_prev_tick && t31 < m_prev_tick31) {
        m_epoch += (1ULL << 31U);
    }
    m_prev_tick31 = t31;
    m_have_prev_tick = true;

    const uint64_t tick64 = m_epoch | static_cast<uint64_t>(t31);
    ++m_summary.edges;
    m_summary.final_level = lvl;

    if (lvl != 0U) {
        if (m_have_rise) {
            const uint64_t period64 = tick64 - m_last_rise_tick;
            const uint32_t period = (period64 > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : static_cast<uint32_t>(period64);
            if (m_summary.cycles == 0U || period < m_summary.min_period_ticks) {
                m_summary.min_period_ticks = period;
            }
            if (m_summary.cycles == 0U || period > m_summary.max_period_ticks) {
                m_summary.max_period_ticks = period;
            }
            m_summary.period_sum_ticks += period64;
            ++m_summary.cycles;
        }
        m_last_rise_tick = tick64;
        m_have_rise = true;
        m_high_open = true;
    } else if (m_high_open) {
        const uint64_t high64 = tick64 - m_last_rise_tick;
        const uint32_t high = (high64 > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : static_cast<uint32_t>(high64);
        if (m_high_count == 0U || high < m_summary.min_high_ticks) {
            m_summary.min_high_ticks = high;
        }
        if (m_high_count == 0U || high > m_summary.max_high_ticks) {
            m_summary.max_high_ticks = high;
        }
        m_summary.high_sum_ticks += high64;
        ++m_high_count;
        m_high_open = false;
    }

    return DecodedEdge{lvl, tick64};
}

void CaptureReducer::addOverflow(uint32_t count)
{
    m_summary.overflow_count += count;
    m_have_rise = false;
    m_high_open = false;
}

ChannelSummary CaptureReducer::snapshot(bool reset_summary)
{
    const ChannelSummary out = m_summary;
    if (reset_summary) {
        const uint8_t chan = m_summary.chan;
        const uint8_t cur_lvl = m_summary.final_level;
        m_summary = ChannelSummary{};
        m_summary.chan = chan;
        m_summary.initial_level = cur_lvl;
        m_summary.final_level = cur_lvl;
        m_have_rise = false;
        m_high_open = false;
        m_high_count = 0;
    }
    return out;
}

bool BulkEdgeBatch::append(DecodedEdge edge)
{
    if (m_packet.count == m_packet.raw_words.size()) {
        return false;
    }
    if (m_packet.count == 0U) {
        m_packet.base_tick = edge.tick64 & ~0x7FFFFFFFULL;
    }
    m_packet.raw_words[m_packet.count++] = CaptureReducer::packStreamWord(edge.level, edge.tick64);
    return true;
}

} // namespace drivelink::fixture
