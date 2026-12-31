#pragma once

// vdev's plant (README.md, "Plant"): it turns every encoder with the motor that belongs to it, on
// the main's own pins and on each simulated aux of bus.sim and bus.spi. It runs on its own thread and
// only uses what any thread but a loop's tick may call.

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>

#include "core_os/detail/timed_wait.hpp"
#include "rtos_native/clock_rule.hpp"

namespace vdev::models {

/// A motor with an encoder: it approaches the speed of its duty with one time constant.
struct PlantMotor {
    /// The speed at full duty, in counts per second (2 rev/s at 1440 counts/rev).
    static constexpr double kFullSpeedCountsPerS = 2880.0;
    static constexpr double kTauS = 0.1;

    double velocity = 0; ///< counts per second
    double position = 0; ///< counts

    void step(double duty, double dt_s);
};

/// Moves every motor by `dt_s`. One caller at a time: vdev's plant thread, or a test.
void stepPlant(double dt_s);

/// The k-th motor on the main's own pins turns its encoder (`attached`, as at the start) or doesn't, and the
/// count stands still. Without a `k`, all of them. Kept across a reboot. False when there is no such place.
bool attachMotor(std::optional<size_t> k, bool attached);

/// Every reading of an encoder that a motor turns is off by up to `counts`, by chance of `seed`. 0: exact.
/// False when it is more than kMaxNoiseCounts.
bool setEncoderNoise(uint32_t counts, uint16_t seed);
inline constexpr uint32_t kMaxNoiseCounts = 1000;

/// The noise of reading `sample` of the main's k-th encoder. Lock-free.
int32_t encoderNoise(size_t k, uint64_t sample);

/// Runs stepPlant() every millisecond of device time, which waits for it as for a loop.
class MotorPlant {
public:
    MotorPlant();
    ~MotorPlant();
    MotorPlant(const MotorPlant &) = delete;
    MotorPlant &operator=(const MotorPlant &) = delete;

private:
    static constexpr uint32_t kPeriodUs = 1000;
    void run();

    std::mutex m_mutex; ///< guards m_stop
    core_os::detail::TimedWait m_wake;
    bool m_stop = false;
    rtos_util::native::ClockHolder m_schedule;
    std::thread m_thread;
};

} // namespace vdev::models
