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

/// Config caller only. Repeats `attempt` until it returns true, for a bounded
/// time: for something that a loop tick, the link RX path, the stream reader or
/// the monitor holds for a moment. Those holders never wait, so only the config
/// side may. Spins first; then sleeps on `wait` (never signalled), which lets a
/// holder that was preempted on this core run again. On a single core, or a
/// holder of lower priority, only the sleeps help. `sleeps` is the bound. On
/// the device a sleep of up to 10 ms rounds up to two ticks, so the default
/// gives up after about 20 ticks (200 ms at 100 Hz); the caller's task does
/// nothing else meanwhile (core_cfg also forwards the subscription streams).
/// @return true once an attempt did, false if none within the bound.
inline constexpr int kWaitSpins = 256;    // a holder is done within microseconds
inline constexpr int kWaitSleeps = 10;
template <typename Attempt>
bool boundedWait(Attempt &&attempt, core_os::Event &wait, uint32_t sleep_us, int sleeps = kWaitSleeps)
{
    for (int i = 0; i < kWaitSpins; ++i) {
        if (attempt()) { return true; }
    }
    for (int i = 0; i < sleeps; ++i) {
        (void)wait.wait(sleep_us);
        if (attempt()) { return true; }
    }
    return false;
}

/// Config caller only. Takes an ownership flag with `boundedWait`.
/// @return true with the flag taken, false if it stayed held.
inline constexpr uint32_t kClaimWaitUs = 1000;
inline bool claimWait(std::atomic_flag &owned, core_os::Event &wait, int sleeps = kWaitSleeps)
{
    return boundedWait([&owned] { return !owned.test_and_set(std::memory_order_acquire); }, wait, kClaimWaitUs, sleeps);
}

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
