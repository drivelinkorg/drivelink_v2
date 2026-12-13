#pragma once

#include <array>
#include <atomic>

#include "core_os/kv_store.hpp"
#include "core_os/periodic_task.hpp"
#include "core_os/periodic_timer.hpp"
#include "stm32_boot/led_code.hpp"
#include "stoppable_task.hpp"

namespace target_stm32h723 {

class StorageTimingBench {
public:
    bool start(core_os::KvInitResult init);
    bool led(uint32_t elapsed_ms, bool show_timing) const;

private:
    struct Sample {
        std::atomic<uint32_t> count{0};
        uint32_t max_late = 0;
        uint32_t missed = 0;
        uint64_t last_deadline_us = 0;

        void record(uint32_t periods, uint32_t period_us, uint32_t limit);
    };

    void run(core_os::KvInitResult init);
    bool storageTest();
    bool timerServiceTest();
    bool check(uint8_t stage, int error);
    rtos_util::StoppableTask m_worker;
    core_os::PeriodicTask m_loop;
    core_os::PeriodicTimer m_timer;
    core_os::PeriodicTimer m_fast_timer;
    Sample m_loop_sample;
    Sample m_timer_sample;
    Sample m_fast_sample;
    std::atomic<stm32_boot::LedCode> m_status{stm32_boot::LedCode::HealthyHeartbeat};
    uint32_t m_counter = 0;
    std::array<uint8_t, 3> m_jedec_id{};
    bool m_formatted = false;
    uint8_t m_failure_stage = 0;
    uint32_t m_failure_code = 0;
};

}  // namespace target_stm32h723
