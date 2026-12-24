#pragma once

#include <array>
#include <cstdint>

#include "core/instance.hpp"
#include "mod_imu_i2c/divisors.hpp"
#include "mod_imu_i2c/model.hpp"

namespace mod_imu_i2c {

/// The module's tick over any model (imu_i2c/D-27, I3): it ages the sample,
/// asks the model for the tick's read and acts on its outcome. A `Fresh`
/// sample gets the live divisors and is published with its own time, or at
/// the read's midpoint with age 0 when the model gives none;
/// `NoNewData` keeps the last sample; `NotReady` clears `valid`; `Failed`
/// clears `valid` and raises `ReadFailed`, which the next published sample
/// clears. Allocation-free; separate from the bus so a test can drive it with
/// a stub model.
class SamplePublisher {
public:
    /// Binds the divisor params of linear_accel, gravity, mag and temperature;
    /// `State` binds those of gyro and accel.
    bool bind(core::InstanceContext &ctx);
    /// One tick of a loop with this period for `instance`: reads through
    /// `model` into `state`.
    void tick(Model &model, State &state, uint32_t period_us, uint8_t instance);

private:
    std::array<AxisDivisors, 3> m_divisors{};
    float m_temperature_scale = 1.0F;
};

} // namespace mod_imu_i2c
