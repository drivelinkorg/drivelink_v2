#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

namespace stm32_usart {

/// A lock-free byte ring for one producer and one consumer, one of them an
/// interrupt handler. `N` is a power of two. The indices run free and wrap
/// with uint32_t arithmetic; the producer publishes with a release store of
/// the head after the bytes, the consumer with one of the tail.
template <size_t N> class Ring {
    static_assert(N != 0U && (N & (N - 1U)) == 0U, "the ring size is a power of two");
    static_assert(N <= (1U << 30U), "the free-running indices must not alias");

public:
    static constexpr size_t kCapacity = N;

    size_t size() const noexcept
    {
        return static_cast<uint32_t>(m_head.load(std::memory_order_acquire) -
                                     m_tail.load(std::memory_order_acquire));
    }
    size_t space() const noexcept { return N - size(); }
    bool empty() const noexcept { return size() == 0U; }

    /// Producer: false when full.
    bool push(uint8_t byte) noexcept
    {
        const uint32_t head = m_head.load(std::memory_order_relaxed);
        if (head - m_tail.load(std::memory_order_acquire) >= N) {
            return false;
        }
        m_data[head & (N - 1U)] = byte;
        m_head.store(head + 1U, std::memory_order_release);
        return true;
    }

    /// Producer: all of `bytes`, or nothing when they do not fit.
    bool pushAll(std::span<const uint8_t> bytes) noexcept
    {
        const uint32_t head = m_head.load(std::memory_order_relaxed);
        if (bytes.size() > N - (head - m_tail.load(std::memory_order_acquire))) {
            return false;
        }
        for (size_t i = 0; i < bytes.size(); ++i) {
            m_data[(head + static_cast<uint32_t>(i)) & (N - 1U)] = bytes[i];
        }
        m_head.store(head + static_cast<uint32_t>(bytes.size()), std::memory_order_release);
        return true;
    }

    /// Consumer: false when empty.
    bool pop(uint8_t &byte) noexcept
    {
        const uint32_t tail = m_tail.load(std::memory_order_relaxed);
        if (m_head.load(std::memory_order_acquire) == tail) {
            return false;
        }
        byte = m_data[tail & (N - 1U)];
        m_tail.store(tail + 1U, std::memory_order_release);
        return true;
    }

    /// Consumer: up to `out.size()` bytes; how many.
    size_t pop(std::span<uint8_t> out) noexcept
    {
        const uint32_t tail = m_tail.load(std::memory_order_relaxed);
        const uint32_t avail = m_head.load(std::memory_order_acquire) - tail;
        const size_t n = out.size() < avail ? out.size() : avail;
        for (size_t i = 0; i < n; ++i) {
            out[i] = m_data[(tail + static_cast<uint32_t>(i)) & (N - 1U)];
        }
        m_tail.store(tail + static_cast<uint32_t>(n), std::memory_order_release);
        return n;
    }

    /// Empty it. Only while neither side runs (the unit's interrupt is off).
    void reset() noexcept
    {
        m_head.store(0U, std::memory_order_relaxed);
        m_tail.store(0U, std::memory_order_relaxed);
    }

private:
    std::array<uint8_t, N> m_data{};
    std::atomic<uint32_t> m_head{0}; ///< written by the producer only
    std::atomic<uint32_t> m_tail{0}; ///< written by the consumer only
};

} // namespace stm32_usart
