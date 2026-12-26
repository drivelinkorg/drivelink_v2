#pragma once

#include <atomic>
#include <cstdint>

#include "core_os/atomics.hpp"

namespace stm32_usb {

enum class LifecycleState : uint8_t {
    Unconfigured = 0,
    Configuring = 1,
    Active = 2,
    Invalidated = 3,
    Restarting = 4,
};

enum class LossReason : uint8_t {
    BusReset = 1,
    Unplugged = 2,
    Suspend = 3,
    Unmount = 4,
    EventQueueOverflow = 5,
};

enum class SuspendAction : uint8_t {
    Ignore = 0,
    DisconnectAndRestart = 1,
};

using LossCallback = void (*)(void* ctx, uint32_t lost_connection, LossReason reason, bool in_isr);

class UsbLifecycle {
public:
    UsbLifecycle() = default;
    UsbLifecycle(const UsbLifecycle&) = delete;
    UsbLifecycle& operator=(const UsbLifecycle&) = delete;

    void setLossCallback(LossCallback cb, void* ctx) noexcept;

    uint32_t connection() const noexcept;
    bool isOpen(uint32_t token) const noexcept;
    LifecycleState state() const noexcept;
    uint32_t generation() const noexcept;
    bool restartPending() const noexcept;
    bool endpointsPotentiallyActive() const noexcept;

    void onControlActivity(bool in_isr) noexcept;
    bool onBusReset(bool in_isr, LossReason reason = LossReason::BusReset) noexcept;
    SuspendAction onSuspend(bool hardware_addressed_or_configured, bool in_isr,
                            bool* newly_requested = nullptr) noexcept;
    SuspendAction onEventQueueOverflow(bool in_isr, bool* newly_requested = nullptr) noexcept;
    void onMounted(bool has_hw_addr) noexcept;
    void onUnmounted() noexcept;
    void onResume(bool in_isr) noexcept;
    bool tryPublish(bool cdc_ready, bool has_hw_addr) noexcept;
    bool beginRestart() noexcept;
    void completeRestart(bool success) noexcept;

private:
    static_assert(core_os::lockFreeAtomic<uint32_t>());

    uint32_t word() const noexcept;
    /// The state word from `old` to `next`; false with the current word in `old` when it had changed.
    bool replaceWord(uint32_t& old, uint32_t next) noexcept;
    /// Invalidate the connection and ask the service task for a restart, once until it begins.
    /// `ignore_when_idle` refuses while unconfigured with no endpoint in use.
    SuspendAction requestRestart(LossReason reason, bool ignore_when_idle, bool in_isr,
                                 bool* newly_requested) noexcept;
    void notifyLoss(uint32_t old_word, LossReason reason, bool in_isr) const noexcept;

    std::atomic<uint32_t> m_word{(1u << 5)};
    std::atomic<uint32_t> m_mount_gen{0u};
    LossCallback m_loss_cb = nullptr;
    void* m_loss_ctx = nullptr;
};

// Service-task owned. Teardown/reinit retries have a single grace window
// until the service has made sustained progress, including while disconnected.
class RecoveryProgress {
public:
    void beginAttempt(int64_t now_us) {
        if (m_recovery_started < 0) {
            m_recovery_started = now_us;
        }
        m_stable_since = -1;
    }

    bool creditAttempt(int64_t now_us) const {
        return m_recovery_started >= 0 && now_us - m_recovery_started < 500'000;
    }

    bool servicePass(int64_t now_us) {
        if (m_recovery_started < 0) {
            return true;
        }
        if (m_stable_since < 0) {
            m_stable_since = now_us;
        }
        if (now_us - m_stable_since >= 100'000) {
            m_recovery_started = -1;
            return true;
        }
        return creditAttempt(now_us);
    }

private:
    int64_t m_recovery_started = -1;
    int64_t m_stable_since = -1;
};

}  // namespace stm32_usb
