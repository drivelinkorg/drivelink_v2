#pragma once

// What the F411's two transports share (spi_transport.*, i2c_transport.*):
// the hooks they start with, the one started driver the vector handlers
// call, the reply load, and the `aux driver:` counter list (the driver's
// counters in its order, then the transport's). The transports need no RTOS:
// the app runs them through RuntimeTransport (runtime_transport.hpp), the
// bootloader from its polling loop.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "drivelink/aux_common/transfer.hpp"
#include "drivelink/aux_runtime/snapshot.hpp"
#include "stm32_slave_buffers/slave_buffers.hpp"

namespace aux_f411 {

/// What a transport is started with: the microsecond clock its interrupts
/// time edges with, and the call its interrupt makes when a transfer is
/// ready for service() (may be null).
struct LinkHooks {
    int64_t (*now_us)() = nullptr;
    void (*ready)(void *ctx) = nullptr;
    void *ctx = nullptr;
};

/// The driver the vector handlers serve: set by the transport's start(), at
/// most one per driver type.
template <typename Driver>
class ActiveDriver {
public:
    /// False if another one is already active.
    static bool claim(Driver &driver)
    {
        Driver *none = nullptr;
        return s_driver.compare_exchange_strong(none, &driver, std::memory_order_acq_rel);
    }
    static void release() { s_driver.store(nullptr, std::memory_order_release); }
    /// One of the driver's interrupt entries, from a vector handler.
    static void call(void (Driver::*entry)())
    {
        Driver *driver = s_driver.load(std::memory_order_acquire);
        if (driver != nullptr) {
            (driver->*entry)();
        }
    }

private:
    static inline std::atomic<Driver *> s_driver{nullptr};
};

/// The link's prepared reply into the driver's TX buffer not in flight, zeros
/// after it (up to `rx_capacity` on SPI, where the transfer's length is the
/// longer of the two frames), and committed: on SPI the filled length, on I2C
/// (`commit_reply_only`) the reply's own, which `partial` counts against.
/// `reply_busy` counts a reply that found both TX buffers busy.
template <typename Driver>
void loadReply(Driver &driver, const drivelink::aux_common::PreparedReply &reply, size_t rx_capacity,
               bool commit_reply_only, std::atomic<uint32_t> &reply_busy)
{
    const std::span<uint8_t> buffer = driver.beginReply();
    if (buffer.empty()) {
        reply_busy.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const size_t filled = stm32_slave_buffers::fillTx(buffer, reply.tx, rx_capacity);
    driver.commitReply(commit_reply_only ? reply.tx.size() : filled);
}

/// The driver's counters by `names` (its `kCounterNames`, in `Counter`
/// order), then `extra`.
template <typename Counter, typename Driver, size_t N, size_t M>
std::array<drivelink::aux_runtime::NamedCounter, N + M>
namedCounters(const Driver &driver, const std::array<const char *, N> &names,
              const std::array<drivelink::aux_runtime::NamedCounter, M> &extra)
{
    std::array<drivelink::aux_runtime::NamedCounter, N + M> named{};
    for (size_t i = 0; i < N; ++i) {
        named[i] = {names[i], &driver.counter(static_cast<Counter>(i))};
    }
    for (size_t i = 0; i < M; ++i) {
        named[N + i] = extra[i];
    }
    return named;
}

} // namespace aux_f411
