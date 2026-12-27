#pragma once

/// The seam between the link task and a slave driver (SPI or I2C, design §7:
/// "a request arrived, here is the prepared reply, an exchange started at
/// t"). The driver's interrupts only capture bytes and timestamps and wake
/// the link task; the link task makes every LinkSlave call.

#include <atomic>
#include <cstdint>
#include <span>

#include "core_os/types.hpp"
#include "drivelink/aux_common/link_slave.hpp"
#include "drivelink/aux_runtime/port.hpp"
#include "drivelink/aux_runtime/snapshot.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace drivelink::aux_runtime {

/// Wakes the link task (a task notification). Safe from an interrupt and
/// from any task; a no-op until the link task binds it.
class Wake {
public:
    void bind(TaskHandle_t task) { m_task.store(task, std::memory_order_release); }

    void DRIVELINK_AUX_ISR fromIsr()
    {
        TaskHandle_t task = m_task.load(std::memory_order_acquire);
        if (task != nullptr) {
            BaseType_t woken = pdFALSE;
            vTaskNotifyGiveFromISR(task, &woken);
            yieldFromIsr(woken);
        }
    }

    void fromTask()
    {
        TaskHandle_t task = m_task.load(std::memory_order_acquire);
        if (task != nullptr) {
            xTaskNotifyGive(task);
        }
    }

private:
    std::atomic<TaskHandle_t> m_task{nullptr};
};

class Transport {
public:
    Transport() = default;
    Transport(const Transport &) = delete;
    Transport &operator=(const Transport &) = delete;
    virtual ~Transport() = default;

    /// Set the peripheral up with the slave's prepared reply loaded. Called
    /// once, from the link task, after LinkSlave::init(). Interrupts the
    /// driver shares state with take its CriticalSection (or the platform's
    /// equivalent) around that state. Returns the platform error (0: ok).
    [[nodiscard]] virtual core_os::Err start(drivelink::aux_common::LinkSlave &slave, Wake &wake) = 0;

    /// From the link task on every wake: hand finished transfers to the
    /// slave (LinkSlave::onTransfer) and load its next reply.
    virtual void service(int64_t now_us) = 0;

    /// LinkSlave::poll() rebuilt the prepared reply (the watchdog latch set):
    /// load it where the driver can do so without touching an exchange.
    virtual void replyChanged(int64_t now_us) = 0;

    /// The driver's counters for the `aux driver:` stats line, in order.
    virtual std::span<const NamedCounter> counters() const = 0;
};

} // namespace drivelink::aux_runtime
