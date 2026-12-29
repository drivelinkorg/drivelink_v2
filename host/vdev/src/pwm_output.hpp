#pragma once

// The simulated output pins: a PWM signal, and the level of a plain output. The modules' loops
// and the monitor write them, the plant reads them: every field is an atomic, so nothing here
// waits or allocates.
#include <algorithm>
#include <atomic>
#include <cstdint>

namespace vdev::models {

class PwmOutput {
public:
    /// The channel starts forced low, with nothing to put out. Setup only.
    void open(uint32_t period) noexcept
    {
        m_forced.store(true);
        m_compare.store(0);
        m_period.store(period);
        m_open.store(true);
    }
    /// The channel is free again.
    void close() noexcept
    {
        m_forced.store(true);
        m_open.store(false);
        m_compare.store(0);
    }
    bool isOpen() const noexcept { return m_open.load(); }
    uint32_t period() const noexcept { return m_period.load(); }

    void setCompare(uint32_t compare) noexcept { m_compare.store(compare); }
    void setForced(bool forced) noexcept { m_forced.store(forced); }

    uint32_t compare() const noexcept { return m_compare.load(); }
    /// The share of the period that the pin is high, from 0 to 1.
    double high() const noexcept
    {
        if (!m_open.load() || m_forced.load()) { return 0.0; }
        return std::min(1.0, static_cast<double>(m_compare.load()) / static_cast<double>(m_period.load()));
    }

private:
    static_assert(std::atomic<uint32_t>::is_always_lock_free && std::atomic<bool>::is_always_lock_free);
    std::atomic<bool> m_open{false};
    std::atomic<bool> m_forced{true};
    std::atomic<uint32_t> m_compare{0};
    std::atomic<uint32_t> m_period{1};
};

/// The level that a plain output drives on `pin` (a motor's DIR); it keeps it when its owner goes.
std::atomic<bool> &pinLevel(uint8_t pin) noexcept;

} // namespace vdev::models
