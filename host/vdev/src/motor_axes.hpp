#pragma once

// The motors and encoders on the main controller's own pins, in the order in which they opened.
// The plant (motor_plant.hpp) turns the k-th shaft with the k-th motor. A motor or encoder that
// closes and opens again within one boot keeps its place.
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "pwm_output.hpp"

namespace vdev::models {

/// Every PWM channel of the H723's timers: more than either board can open.
inline constexpr size_t kMaxAxes = 32;

/// What an encoder or a motor is on: its unit, and its channel where a unit has several.
struct AxisKey {
    uint8_t unit = 0;
    uint8_t channel = 0;
    bool operator==(const AxisKey &) const = default;
};

/// A motor driver's two inputs.
struct MotorSignal {
    const PwmOutput *pwm = nullptr;
    uint8_t dir_pin = 0;
    /// What the driver makes of them: from -1 to 1, 0 without a motor.
    double drive() const;
};

/// Gives the motor output on `key` its place. Setup only.
void placeMotor(AxisKey key, MotorSignal signal);

/// An encoder counter on the shaft of its place.
class ShaftCounter {
public:
    /// Starts at 0, wherever the shaft stands. Setup only.
    void open(AxisKey key);
    /// The counts since open(), with the plant's noise. One reader.
    int64_t read();

private:
    size_t m_place = 0;
    int64_t m_start = 0;
    uint64_t m_reads = 0;
};

/// The k-th motor's signal; without a PWM when there is none.
MotorSignal motorAt(size_t k);
/// Where the k-th encoder's shaft stands, in counts. The plant turns it.
std::atomic<int64_t> &shaftAt(size_t k);

/// A new boot: no places are taken and every shaft is at rest. After the old core is gone.
void newBoot();
/// Changes with each newBoot().
uint32_t bootNumber();

} // namespace vdev::models
