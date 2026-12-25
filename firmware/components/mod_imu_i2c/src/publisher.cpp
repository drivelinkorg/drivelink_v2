#include "mod_imu_i2c/publisher.hpp"

#include <cmath>

#include "core_os/clock.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/type_imu_i2c.hpp"

namespace mod_imu_i2c {
namespace {
namespace d = drivelink::protocol::defs::imu_i2c;
namespace codes = drivelink::protocol::defs::diag::codes::imu_i2c;

// The live measurement divisors only the publisher needs, in bind order (the
// temperature divisor is separate).
constexpr std::array<AxisDivisorRow<Sample>, 3> kDivisors{{
    {&Sample::linear_accel, {d::kCalibrationLinearAccelScaleX, d::kCalibrationLinearAccelScaleY,
                             d::kCalibrationLinearAccelScaleZ}},
    {&Sample::gravity, {d::kCalibrationGravityScaleX, d::kCalibrationGravityScaleY, d::kCalibrationGravityScaleZ}},
    {&Sample::mag, {d::kCalibrationMagScaleX, d::kCalibrationMagScaleY, d::kCalibrationMagScaleZ}},
}};
} // namespace

bool State::bind(core::InstanceContext &ctx)
{
    return bno055::State::bind(ctx) && mpu6050.bind(ctx) &&
           ctx.bindParam(d::kFusionGain, &fusion.gain) &&
           ctx.bindParam(d::kFusionAccelRejection, &fusion.accel_rejection_deg) &&
           gyro_divisors.bind(ctx, {d::kCalibrationGyroScaleX, d::kCalibrationGyroScaleY,
                                    d::kCalibrationGyroScaleZ}) &&
           accel_divisors.bind(ctx, {d::kCalibrationAccelScaleX, d::kCalibrationAccelScaleY,
                                     d::kCalibrationAccelScaleZ});
}

bool SamplePublisher::bind(core::InstanceContext &ctx)
{
    return bindAxisDivisors(ctx, kDivisors, m_divisors) &&
           ctx.bindParam(d::kCalibrationTemperatureScale, &m_temperature_scale);
}

void SamplePublisher::tick(Model &model, State &state, uint32_t period_us, uint8_t instance)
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
    const auto outcome = model.readSample({before, period_us}, sample);
    status.available = model.availability();
    switch (outcome.kind) {
    case ReadOutcome::Kind::Fresh: {
        const auto after = core_os::nowUs();
        state.gyro_divisors.apply(sample.gyro);
        state.accel_divisors.apply(sample.accel);
        applyAxisDivisors(kDivisors, m_divisors, sample);
        sample.temperature = static_cast<int32_t>(std::lround(
            static_cast<float>(sample.temperature) / m_temperature_scale));
        state.sample = sample;
        status.publish(model.sampling(), status.available,
                       outcome.sample_us.value_or(SampleStatus::readMidpointUs(before, after)));
        if (outcome.sample_us) {
            status.age(after);
        }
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
