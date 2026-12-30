// core_os::Mutex and core_os::Event, native backend.

#include "core_os/event.hpp"
#include "core_os/mutex.hpp"
#include "core_os/realtime.hpp"
#include "rtos_native/device_clock.hpp"

namespace core_os {

// -- Mutex ---------------------------------------------------------------------

Mutex::Mutex() = default;
Mutex::~Mutex() = default;

void Mutex::lock()
{
    recordRealtimeViolation();
    m_state.mutex.lock();
}

bool Mutex::tryLock()
{
    return m_state.mutex.try_lock();
}

void Mutex::unlock()
{
    m_state.mutex.unlock();
}

// -- Event ---------------------------------------------------------------------

Event::Event() = default;
Event::~Event() = default;

void Event::signal()
{
    // Natively this takes a std::mutex for a few instructions. It is a test
    // backend; the device's signal is a non-blocking semaphore give.
    {
        std::lock_guard<std::mutex> lock(m_state.mutex);
        m_state.set = true;
    }
    m_state.wake.notify();
}

bool Event::wait(uint32_t timeout_us)
{
    recordRealtimeViolation();
    std::unique_lock<std::mutex> lock(m_state.mutex);
    if (!m_state.set && timeout_us > 0U) {
        const int64_t deadline = rtos_util::native::deviceUs() + timeout_us;
        const rtos_util::native::WaitInBody in_body(deadline);
        (void)m_state.wake.waitUntil(lock, deadline, [this] { return m_state.set; });
    }
    const bool was_set = m_state.set;
    m_state.set = false;
    return was_set;
}

void Event::clear()
{
    std::lock_guard<std::mutex> lock(m_state.mutex);
    m_state.set = false;
}

} // namespace core_os
