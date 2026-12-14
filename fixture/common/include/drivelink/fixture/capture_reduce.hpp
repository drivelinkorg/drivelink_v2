#pragma once

#include "drivelink/fixture/protocol.hpp"

#include <cstdint>

namespace drivelink::fixture {

struct DecodedEdge {
    uint8_t level = 0;
    uint64_t tick64 = 0;
};

/// Number of writes since a previous sample of a periodically reloaded DMA count.
constexpr uint32_t captureDmaAdvance(uint32_t previous, uint32_t remaining, uint32_t reload)
{
    const uint32_t position = remaining == 0U ? 0U : reload - remaining;
    return position >= previous ? position - previous : reload - previous + position;
}

constexpr uint32_t captureRingLoss(uint32_t producer, uint32_t consumed, uint32_t capacity)
{
    const uint32_t unread = producer - consumed;
    return unread > capacity ? unread - capacity : 0U;
}

/// Pure edge-timestamp reducer converting 32-bit PIO capture words into monotonic 64-bit ticks
/// and single-channel `ChannelSummary` statistics.
class CaptureReducer {
public:
    void reset(uint8_t chan, uint8_t initial_level);

    /// Convert raw PIO word `(level << 31) | X[30:0]` into monotonic 31-bit tick `t31`
    /// where `X` counts down from `0xFFFFFFFF` at `capture_tick_hz`.
    static constexpr uint32_t rawWordToTick31(uint32_t pio_word)
    {
        return (0x7FFFFFFFU - (pio_word & 0x7FFFFFFFU)) & 0x7FFFFFFFU;
    }

    static constexpr uint8_t rawWordLevel(uint32_t pio_word)
    {
        return static_cast<uint8_t>((pio_word >> 31U) & 0x01U);
    }

    static constexpr uint32_t packStreamWord(uint8_t level, uint64_t tick64)
    {
        return (static_cast<uint32_t>(level & 0x01U) << 31U) |
               static_cast<uint32_t>(tick64 & 0x7FFFFFFFULL);
    }

    /// Feed one raw PIO word and return its monotonic 64-bit timestamp and level.
    DecodedEdge feedPioWord(uint32_t pio_word);

    /// Feed one pre-decoded monotonic 31-bit tick + level (e.g. unit tests).
    DecodedEdge feedTick31(uint8_t level, uint32_t tick31);

    void addOverflow(uint32_t count);

    ChannelSummary snapshot(bool reset_summary);
    const ChannelSummary &summary() const { return m_summary; }
    uint32_t highCount() const { return m_high_count; }

private:
    ChannelSummary m_summary{};
    uint64_t m_epoch = 0;
    uint32_t m_prev_tick31 = 0;
    bool m_have_prev_tick = false;
    uint64_t m_last_rise_tick = 0;
    bool m_have_rise = false;
    bool m_high_open = false;
    uint32_t m_high_count = 0;
};

/// Bounded USB staging. The caller decides whether a full batch can be sent or must be dropped.
class BulkEdgeBatch {
public:
    bool append(DecodedEdge edge);
    void clear() { m_packet.count = 0U; m_packet.base_tick = 0U; }
    const BulkEdgeStreamPacket &packet() const { return m_packet; }

private:
    BulkEdgeStreamPacket m_packet{};
};

} // namespace drivelink::fixture
