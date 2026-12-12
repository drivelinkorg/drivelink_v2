#pragma once

#include <array>
#include <cstdint>

#include "stm32_boot/handoff.hpp"

namespace stm32_core_os {

struct Participant {
    uint8_t slot = UINT8_MAX;
    uint32_t generation = 0;
    explicit operator bool() const { return slot != UINT8_MAX; }
};

template <size_t Capacity>
class WatchdogSupervisor {
public:
    static_assert(Capacity < UINT8_MAX);
    Participant add(const char* name, uint64_t now, uint64_t limit) {
        if (!name || !*name || !limit) {
            return {};
        }
        for (uint8_t slot = 0; slot < Capacity; ++slot) {
            auto& entry = m_participants[slot];
            if (!entry.limit) {
                ++entry.generation;
                entry.last = now;
                entry.limit = limit;
                entry.name = {};
                for (size_t i = 0; i < entry.name.size() && name[i]; ++i) {
                    entry.name[i] = name[i];
                }
                return {slot, entry.generation};
            }
        }
        return {};
    }

    void remove(Participant p) {
        if (auto* entry = find(p)) {
            entry->limit = 0;
        }
    }
    void beat(Participant p, uint64_t now) {
        if (auto* entry = find(p)) {
            entry->last = now;
        }
    }
    void retime(Participant p, uint64_t now, uint64_t limit) {
        if (auto* entry = find(p); entry && limit) {
            entry->last = now;
            entry->limit = limit;
        }
    }
    Participant expired(uint64_t now, stm32_boot::WatchdogName& name) const {
        for (uint8_t slot = 0; slot < Capacity; ++slot) {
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
};

}  // namespace stm32_core_os
