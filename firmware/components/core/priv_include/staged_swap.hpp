#pragma once

#include <atomic>
#include <cstdint>

#include "core/status.hpp"
#include "core_os/clock.hpp"
#include "core_os/event.hpp"
#include "core_os/types.hpp"

namespace core::detail {

/// The handshake that hands staged data to a loop: the config caller fills it
/// while Idle and publishes Ready, the loop claims it as Applying and
/// publishes Applied, and the caller takes the result and returns to Idle.
enum class Swap : uint8_t { Idle, Ready, Applying, Applied };
static_assert(core_os::lockFreeAtomic<Swap>());

/// Config caller only. Waits until the loop has applied the staged data; the
/// caller then reads the result and stores Idle. Fails `Busy`/`StagingBusy`
/// when nothing is staged, and `Busy`/`Withdrawn` when the loop has not
/// claimed the data by `timeout_us` (it is Idle again, with no effect). Data
/// that the loop is already applying is waited for past the timeout.
inline Status awaitApplied(std::atomic<Swap> &swap, core_os::Event &applied, uint32_t timeout_us)
{
    if (swap.load(std::memory_order_acquire) == Swap::Idle) {
        return Status::fail(Result::Busy, Detail::StagingBusy);
    }
    const auto deadline = core_os::nowUs() + timeout_us;
    while (swap.load(std::memory_order_acquire) != Swap::Applied) {
        const auto now = core_os::nowUs();
        if (now >= deadline) {
            auto expected = Swap::Ready;
            if (swap.compare_exchange_strong(expected, Swap::Idle, std::memory_order_acq_rel)) {
                return Status::fail(Result::Busy, Detail::Withdrawn);
            }
        }
        (void)applied.wait(now < deadline ? static_cast<uint32_t>(deadline - now) : 1000U);
    }
    return {};
}

} // namespace core::detail
