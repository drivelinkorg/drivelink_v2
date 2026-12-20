#pragma once

/// Who feeds a hardware watchdog that only one task should feed at a time
/// (the STM32 IWDG): the link task once it has put itself on the watchdog
/// (`TaskWatchdog::add()`), another task (the console) before that and after
/// `remove()`. So a link task that hangs resets the board, and a link that
/// never starts (a failed transport, a board check that refused the link)
/// does not reset-loop it. Pure: tested natively.

#include <atomic>

namespace drivelink::aux_runtime {

class WatchdogHandover {
public:
    /// The link task takes the watchdog over.
    void linkAdded() { m_link_owns.store(true, std::memory_order_release); }
    /// The link task gives it back (it is stopping).
    void linkRemoved() { m_link_owns.store(false, std::memory_order_release); }
    /// The link task's feed: true when it should feed.
    bool linkFeeds() const { return m_link_owns.load(std::memory_order_acquire); }
    /// The other task's feed: true when it should feed.
    bool fallbackFeeds() const { return !m_link_owns.load(std::memory_order_acquire); }
    bool linkOwns() const { return m_link_owns.load(std::memory_order_acquire); }

private:
    std::atomic<bool> m_link_owns{false};
};

} // namespace drivelink::aux_runtime
