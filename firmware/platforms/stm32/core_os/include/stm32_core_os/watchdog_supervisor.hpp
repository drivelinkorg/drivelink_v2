#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include "stm32_boot/handoff.hpp"

namespace stm32_core_os {

struct Participant {
    uint8_t slot = UINT8_MAX;
    uint32_t generation = 0;
    explicit operator bool() const { return slot != UINT8_MAX; }
};

// A large tolerance covers tick quantization and preemption around the sample.
constexpr bool watchdogClockAdvances(uint64_t timer_delta_us, uint64_t scheduler_delta_us)
{
    return scheduler_delta_us < 40'000 ||
           (timer_delta_us >= scheduler_delta_us / 2 &&
            timer_delta_us - scheduler_delta_us / 2 <= scheduler_delta_us * 2);
}

template <size_t Capacity>
class WatchdogSupervisor {
public:
    static_assert(Capacity < UINT8_MAX);
    Participant add(const char* name, uint64_t now, uint64_t limit) {
        if (!name || !*name || !limit) {
            return {};
        }
        for (uint8_t slot = 0; slot < uint8_t{Capacity}; ++slot) {
            auto& entry = m_participants[slot];
            if (!entry.limit) {
                ++entry.generation;
                entry.last = now;
                entry.limit = limit;
                entry.next_limit = limit;
                entry.retimed = false;
                entry.name = {};
                for (size_t i = 0; i < entry.name.size() && name[i]; ++i) {
                    entry.name[i] = name[i];
                }
                return {slot, entry.generation};
            }
        }
        return {};
    }

    void remove(Participant p, uint64_t now) {
        if (auto* entry = find(p)) {
            if (!m_removed_overdue && now - entry->last >= entry->limit) {
                m_removed_overdue = entry->name;
            }
            entry->limit = 0;
        }
    }
    void beat(Participant p, uint64_t now) {
        if (auto* entry = find(p); entry && now - entry->last < entry->limit) {
            entry->last = now;
            entry->limit = entry->next_limit;
            entry->retimed = false;
        }
    }
    void retime(Participant p, uint64_t now, uint64_t limit) {
        if (auto* entry = find(p); entry && limit && now - entry->last < entry->limit) {
            entry->next_limit = limit;
            const auto age = now - entry->last;
            const auto transition_limit = UINT64_MAX - age < limit ? UINT64_MAX : age + limit;
            if (!entry->retimed || transition_limit < entry->limit) {
                entry->limit = transition_limit;
            }
            entry->retimed = true;
        }
    }
    enum class Health { Healthy, NewlyExpired, Expired };

    Health check(uint64_t now, bool timer_ok, stm32_boot::WatchdogName& name) {
        if (m_expired) {
            return Health::Expired;
        }
        if (!timer_ok) {
            name = {'t','i','m','5','_','c','l','o','c','k'};
        } else if (m_removed_overdue) {
            name = *m_removed_overdue;
        } else if (!expired(now, name)) {
            return Health::Healthy;
        }
        m_expired = true;
        return Health::NewlyExpired;
    }

    Participant expired(uint64_t now, stm32_boot::WatchdogName& name) const {
        for (uint8_t slot = 0; slot < uint8_t{Capacity}; ++slot) {
            const auto& entry = m_participants[slot];
            if (entry.limit && now - entry.last >= entry.limit) {
                name = entry.name;
                return {slot, entry.generation};
            }
        }
        return {};
    }

private:
    struct Entry {
        stm32_boot::WatchdogName name{};
        uint64_t last = 0;
        uint64_t limit = 0;
        uint64_t next_limit = 0;
        bool retimed = false;
        uint32_t generation = 0;
    };
    Entry* find(Participant p) {
        if (p.slot >= Capacity) {
            return nullptr;
        }
        auto& entry = m_participants[p.slot];
        return entry.limit && entry.generation == p.generation ? &entry : nullptr;
    }
    std::array<Entry, Capacity> m_participants{};
    std::optional<stm32_boot::WatchdogName> m_removed_overdue;
    bool m_expired = false;
};

}  // namespace stm32_core_os
