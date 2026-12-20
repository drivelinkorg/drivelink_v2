#include "mod_imu_i2c/publisher.hpp"

#include <cmath>

#include "core_os/clock.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/type_imu_i2c.hpp"

namespace mod_imu_i2c {
namespace {
namespace d = drivelink::protocol::defs::imu_i2c;
namespace codes = drivelink::protocol::defs::diag::codes::imu_i2c;

// The live measurement divisors, in bind order (the temperature divisor is separate).
constexpr std::array<AxisDivisorRow<Sample>, 5> kDivisors{{
    {&Sample::gyro, {d::kCalibrationGyroScaleX, d::kCalibrationGyroScaleY, d::kCalibrationGyroScaleZ}},
    {&Sample::accel, {d::kCalibrationAccelScaleX, d::kCalibrationAccelScaleY, d::kCalibrationAccelScaleZ}},
    {&Sample::linear_accel, {d::kCalibrationLinearAccelScaleX, d::kCalibrationLinearAccelScaleY,
                             d::kCalibrationLinearAccelScaleZ}},
    {&Sample::gravity, {d::kCalibrationGravityScaleX, d::kCalibrationGravityScaleY, d::kCalibrationGravityScaleZ}},
    {&Sample::mag, {d::kCalibrationMagScaleX, d::kCalibrationMagScaleY, d::kCalibrationMagScaleZ}},
}};
} // namespace

bool SamplePublisher::bind(core::InstanceContext &ctx)
{
    return bindAxisDivisors(ctx, kDivisors, m_divisors) &&
           ctx.bindParam(d::kCalibrationTemperatureScale, &m_temperature_scale);
}

void SamplePublisher::setDivisors(float value)
{
    for (auto &divisors : m_divisors) {
        divisors.value.fill(value);
    }
    m_temperature_scale = value;
}

void SamplePublisher::tick(Model &model, State &state, const TickInfo &tick, uint8_t instance)
{
    auto &status = state.status;
    const auto before = core_os::nowUs();
    status.age(before);
    if (!model.sampling()) {
        status.valid = false;
        status.available = 0;
        return;
    }
    Sample sample;
    const auto outcome = model.readSample(tick, sample);
    status.available = model.availability();
    switch (outcome.kind) {
    case ReadOutcome::Kind::Fresh: {
        const auto sample_us = SampleStatus::readMidpointUs(before, core_os::nowUs());
        applyAxisDivisors(kDivisors, m_divisors, sample);
        sample.temperature = static_cast<int32_t>(std::lround(
            static_cast<float>(sample.temperature) / m_temperature_scale));
        state.sample = sample;
        status.publish(model.sampling(), status.available, sample_us);
        SampleStatus::readSucceeded(codes::kReadFailed, instance);
        break;
    }
    case ReadOutcome::Kind::NoNewData:
        break; // the age advanced above; valid and count stay
    case ReadOutcome::Kind::NotReady:
        status.invalidate(core_os::nowUs());
        break;
    case ReadOutcome::Kind::Failed:
        status.readFailed(core_os::nowUs(), codes::kReadFailed, instance);
        break;
    }
}

} // namespace mod_imu_i2c
