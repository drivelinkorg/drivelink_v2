#include "stm32_usb/usb_lifecycle.hpp"

namespace stm32_usb {
namespace {

constexpr uint32_t kEpActiveBit = 1u << 0;
constexpr uint32_t kRestartBit = 1u << 1;
constexpr uint32_t kStateShift = 2u;
constexpr uint32_t kStateMask = 0x7u << kStateShift;
constexpr uint32_t kGenShift = 5u;
constexpr uint32_t kMaxGen = (1u << 27) - 1u;

constexpr uint32_t getGen(uint32_t word) noexcept {
    return word >> kGenShift;
}

constexpr LifecycleState getState(uint32_t word) noexcept {
    return static_cast<LifecycleState>((word & kStateMask) >> kStateShift);
}

constexpr bool getRestart(uint32_t word) noexcept {
    return (word & kRestartBit) != 0u;
}

constexpr bool getEpActive(uint32_t word) noexcept {
    return (word & kEpActiveBit) != 0u;
}

constexpr uint32_t packWord(uint32_t gen, LifecycleState state, bool restart, bool ep_active) noexcept {
    return (gen << kGenShift) |
           ((static_cast<uint32_t>(state) << kStateShift) & kStateMask) |
           (restart ? kRestartBit : 0u) |
           (ep_active ? kEpActiveBit : 0u);
}

constexpr uint32_t nextGen(uint32_t gen) noexcept {
    return (gen >= kMaxGen || gen == 0u) ? 1u : (gen + 1u);
}

constexpr uint32_t wordToConnection(uint32_t word) noexcept {
    const uint32_t gen = getGen(word);
    const uint32_t active = (getState(word) == LifecycleState::Active) ? 1u : 0u;
    return (gen << 1) | active;
}

constexpr bool hadTrafficOrSession(uint32_t word) noexcept {
    const auto st = getState(word);
    return st == LifecycleState::Active || st == LifecycleState::Configuring || getEpActive(word);
}

}  // namespace

void UsbLifecycle::setLossCallback(LossCallback cb, void* ctx) noexcept {
    m_loss_ctx = ctx;
    m_loss_cb = cb;
}

uint32_t UsbLifecycle::word() const noexcept {
    return m_word.load(std::memory_order_acquire);
}

bool UsbLifecycle::replaceWord(uint32_t& old, uint32_t next) noexcept {
    return m_word.compare_exchange_weak(old, next, std::memory_order_acq_rel, std::memory_order_acquire);
}

uint32_t UsbLifecycle::connection() const noexcept {
    return wordToConnection(word());
}

bool UsbLifecycle::isOpen(uint32_t token) const noexcept {
    return (token & 1u) != 0u && token == connection();
}

LifecycleState UsbLifecycle::state() const noexcept {
    return getState(word());
}

uint32_t UsbLifecycle::generation() const noexcept {
    return getGen(word());
}

bool UsbLifecycle::restartPending() const noexcept {
    return getRestart(word());
}

bool UsbLifecycle::endpointsPotentiallyActive() const noexcept {
    return getEpActive(word());
}

void UsbLifecycle::notifyLoss(uint32_t old_word, LossReason reason, bool in_isr) const noexcept {
    if (m_loss_cb != nullptr && hadTrafficOrSession(old_word)) {
        m_loss_cb(m_loss_ctx, wordToConnection(old_word), reason, in_isr);
    }
}

void UsbLifecycle::onControlActivity(bool /*in_isr*/) noexcept {
    uint32_t old = word();
    for (;;) {
        const auto st = getState(old);
        if (st == LifecycleState::Restarting || st == LifecycleState::Invalidated || getRestart(old)) {
            return;
        }
        if (st == LifecycleState::Unconfigured) {
            const uint32_t next = packWord(getGen(old), LifecycleState::Configuring, false, true);
            if (replaceWord(old, next)) {
                return;
            }
        } else if (!getEpActive(old)) {
            const uint32_t next = packWord(getGen(old), st, false, true);
            if (replaceWord(old, next)) {
                return;
            }
        } else {
            return;
        }
    }
}

bool UsbLifecycle::onBusReset(bool in_isr, LossReason reason) noexcept {
    uint32_t old = word();
    for (;;) {
        const auto st = getState(old);
        const uint32_t gen = nextGen(getGen(old));
        const bool restart = getRestart(old);
        if (st == LifecycleState::Restarting) {
            const uint32_t next = packWord(gen, LifecycleState::Restarting, restart, false);
            if (replaceWord(old, next)) {
                return false;
            }
            continue;
        }
        const uint32_t next = packWord(gen, LifecycleState::Invalidated, restart, false);
        if (replaceWord(old, next)) {
            notifyLoss(old, reason, in_isr);
            return hadTrafficOrSession(old);
        }
    }
}

SuspendAction UsbLifecycle::requestRestart(LossReason reason, bool ignore_when_idle, bool in_isr,
                                           bool* newly_requested) noexcept {
    if (newly_requested != nullptr) {
        *newly_requested = false;
    }
    uint32_t old = word();
    for (;;) {
        const auto st = getState(old);
        if (getRestart(old)) {
            return SuspendAction::DisconnectAndRestart;
        }
        if (ignore_when_idle && st == LifecycleState::Unconfigured && !getEpActive(old)) {
            return SuspendAction::Ignore;
        }
        // During a restart the state stays: completeRestart() sees the request and starts another.
        const bool restarting = st == LifecycleState::Restarting;
        const uint32_t next = packWord(nextGen(getGen(old)), restarting ? st : LifecycleState::Invalidated,
                                       true, false);
        if (replaceWord(old, next)) {
            if (newly_requested != nullptr) {
                *newly_requested = true;
            }
            if (!restarting) {
                notifyLoss(old, reason, in_isr);
            }
            return SuspendAction::DisconnectAndRestart;
        }
    }
}

SuspendAction UsbLifecycle::onSuspend(bool hardware_addressed_or_configured, bool in_isr,
                                      bool* newly_requested) noexcept {
    return requestRestart(LossReason::Suspend, !hardware_addressed_or_configured, in_isr, newly_requested);
}

SuspendAction UsbLifecycle::onEventQueueOverflow(bool in_isr, bool* newly_requested) noexcept {
    return requestRestart(LossReason::EventQueueOverflow, false, in_isr, newly_requested);
}

void UsbLifecycle::onMounted(bool has_hw_addr) noexcept {
    if (!has_hw_addr) {
        return;
    }
    uint32_t old = word();
    for (;;) {
        const auto st = getState(old);
        if (st == LifecycleState::Restarting || getRestart(old)) {
            return;
        }
        const uint32_t gen = getGen(old);
        m_mount_gen.store(gen, std::memory_order_release);
        const uint32_t next = packWord(gen, LifecycleState::Configuring, false, true);
        if (replaceWord(old, next)) {
            return;
        }
    }
}

void UsbLifecycle::onUnmounted() noexcept {
    (void)onBusReset(false, LossReason::Unmount);
}

void UsbLifecycle::onResume(bool /*in_isr*/) noexcept {
    // Resume must never publish a connection or cancel a pending restart.
}

bool UsbLifecycle::tryPublish(bool cdc_ready, bool has_hw_addr) noexcept {
    if (!cdc_ready || !has_hw_addr) {
        return false;
    }
    uint32_t old = word();
    for (;;) {
        if (getState(old) != LifecycleState::Configuring || getRestart(old)) {
            return false;
        }
        const uint32_t gen = getGen(old);
        if (gen != m_mount_gen.load(std::memory_order_acquire)) {
            return false;
        }
        const uint32_t next = packWord(gen, LifecycleState::Active, false, true);
        if (replaceWord(old, next)) {
            return true;
        }
    }
}

bool UsbLifecycle::beginRestart() noexcept {
    uint32_t old = word();
    for (;;) {
        if (!getRestart(old) || getState(old) == LifecycleState::Restarting) {
            return false;
        }
        const uint32_t next = packWord(nextGen(getGen(old)), LifecycleState::Restarting, false, false);
        if (replaceWord(old, next)) {
            return true;
        }
    }
}

void UsbLifecycle::completeRestart(bool success) noexcept {
    uint32_t old = word();
    for (;;) {
        const auto st = getState(old);
        if (st != LifecycleState::Restarting) {
            return;
        }
        const uint32_t gen = nextGen(getGen(old));
        const bool restart_again = !success || getRestart(old);
        const auto next_state =
            restart_again ? LifecycleState::Invalidated : LifecycleState::Unconfigured;
        const uint32_t next = packWord(gen, next_state, restart_again, false);
        if (replaceWord(old, next)) {
            return;
        }
    }
}

}  // namespace stm32_usb
