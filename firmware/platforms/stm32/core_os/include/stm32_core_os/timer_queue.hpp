#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace stm32_core_os {

inline constexpr uint8_t kNoTimer = UINT8_MAX;
// H723 supports the full Core rate range (up to 2 kHz) per slot.
inline constexpr uint32_t kMinPeriodicUs = 500;

struct CallbackTimerId {
    uint8_t slot = kNoTimer;
    uint32_t generation = 0;
    bool matches(uint32_t current) const { return generation == current; }
};

/// Fixed slots with absolute deadlines. The owner serializes access.
template <size_t Capacity>
class TimerQueue {
public:
    static_assert(Capacity < kNoTimer);

    uint8_t reserve() {
        for (uint8_t i = 0; i < uint8_t{Capacity}; ++i) {
            if (!m_entries[i].allocated) {
                m_entries[i].allocated = true;
                return i;
            }
        }
        return kNoTimer;
    }

    bool arm(uint8_t slot, uint64_t deadline, uint32_t period) {
        if (slot >= Capacity || !m_entries[slot].allocated) {
            return false;
        }
        m_entries[slot] = {deadline, period, true};
        return true;
    }

    void disarm(uint8_t slot) { m_entries[slot].deadline = UINT64_MAX; }
    void release(uint8_t slot) { m_entries[slot] = {}; }
    bool active(uint8_t slot) const { return slot < Capacity && m_entries[slot].deadline != UINT64_MAX; }
    uint64_t deadline(uint8_t slot) const { return m_entries[slot].deadline; }

    uint64_t next() const {
        uint64_t earliest = UINT64_MAX;
        for (const auto& entry : m_entries) {
            if (entry.deadline < earliest) {
                earliest = entry.deadline;
            }
        }
        return earliest;
    }

    uint32_t expire(uint8_t slot, uint64_t now) {
        if (!active(slot) || m_entries[slot].deadline > now) {
            return 0;
        }
        auto& entry = m_entries[slot];
        if (!entry.period) {
            disarm(slot);
            return 1;
        }
        const uint64_t late = now - entry.deadline;
        const uint64_t elapsed = late / entry.period + 1;
        entry.deadline = now + (entry.period - late % entry.period);
        return elapsed > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(elapsed);
    }

private:
    struct Entry {
        uint64_t deadline = UINT64_MAX;
        uint32_t period = 0;
        bool allocated = false;
    };
    std::array<Entry, Capacity> m_entries{};
};

}  // namespace stm32_core_os
