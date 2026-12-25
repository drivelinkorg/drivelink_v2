#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

#include "mod_bus/bus.hpp"
#include "mod_bus/i2c_registers.hpp"

namespace mod_bus {

constexpr uint32_t bitTimeUs(uint32_t hz, size_t bits)
{
    return static_cast<uint32_t>((bits * uint64_t{1'000'000} + hz - 1U) / hz);
}

constexpr uint32_t spiTimeUs(uint32_t hz, size_t tx, size_t rx)
{
    return bitTimeUs(hz, 8U * drivelink::protocol::aux_link::roundUp4(std::max(tx, rx))) + 26U;
}

constexpr uint32_t i2cTimeUs(uint32_t hz, size_t tx, size_t rx)
{
    // Two address bytes and a bit time each for START, repeated START and STOP.
    return bitTimeUs(hz, 9U * (tx + rx + 2U) + 3U) + 130U;
}

/// A register client's worst tick: every transfer selects its register.
constexpr uint32_t i2cTimeUs(uint32_t hz, const RegisterBudget &budget)
{
    return bitTimeUs(hz, 9U * budget.bytes + 30U * budget.transfers) + static_cast<uint32_t>(130U * budget.transfers);
}

constexpr size_t kI2cAddresses = 128U;
constexpr uint8_t kF411RomAddress = 0x39;

constexpr bool validI2cNode(uint8_t address)
{
    return address >= 0x08 && address <= 0x77 && address != kF411RomAddress;
}

class BusBudget {
public:
    void beginTick()
    {
        m_credited_us = 0;
        m_client_us = 0;
    }

    /// Credits a register client's transfer. All of a client's transfers in one
    /// tick together get at most its estimate. They follow each other, because
    /// modules tick in turn, so only the last client's sum is kept.
    void accountInTick(uint8_t node, uint32_t measured_us)
    {
        if (node != m_client) {
            m_client = node;
            m_client_us = 0;
        }
        const uint32_t credit = std::min(measured_us, m_estimates[node] - std::min(m_estimates[node], m_client_us));
        m_client_us += credit;
        m_credited_us += credit;
    }

    void set(uint8_t node, uint32_t exchange_us)
    {
        if (node >= m_estimates.size()) {
            return;
        }
        m_total_us -= m_estimates[node];
        m_estimates[node] = exchange_us;
        m_total_us += exchange_us;
    }

    bool overloaded(uint32_t period_us, uint32_t before_end_us) const
    {
        constexpr uint32_t kBudgetDivisor = 2;
        // The estimate is already in the bus total. Leave any excess time
        // from the transfer, for example clock stretching, in the loop runtime.
        const uint32_t other_us = before_end_us - std::min(before_end_us, m_credited_us);
        const uint32_t remaining_us = period_us - std::min(period_us, other_us);
        return m_total_us > remaining_us / kBudgetDivisor;
    }

private:
    std::array<uint32_t, kI2cAddresses> m_estimates{};
    uint64_t m_total_us = 0;
    uint32_t m_credited_us = 0;
    uint32_t m_client_us = 0; ///< credited this tick to m_client
    uint8_t m_client = 0;
};

class OverloadLatch {
public:
    bool update(bool overloaded, uint32_t period_us, uint32_t elapsed)
    {
        constexpr uint32_t kClearUs = 1'000'000;
        if (overloaded || elapsed != 1U) {
            m_in_budget_us = 0;
            m_active |= overloaded;
        } else if (m_active) {
            m_in_budget_us += std::min(period_us, kClearUs);
            m_active = m_in_budget_us < kClearUs;
        }
        return m_active;
    }

private:
    uint32_t m_in_budget_us = 0;
    bool m_active = false;
};

} // namespace mod_bus
