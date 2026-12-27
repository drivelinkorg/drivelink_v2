#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "core/instance.hpp"
#include "core_os/types.hpp"
#include "mod_bus/i2c_register_client.hpp"
#include "mod_bus/i2c_registers.hpp"
#include "mod_imu_i2c/bno055/state.hpp"
#include "mod_imu_i2c/divisors.hpp"
#include "mod_imu_i2c/mpu6050/config.hpp"

namespace mod_imu_i2c {

// The published sample and the signal state of type 48. They keep the
// BNO055's layout, which holds every signal of the type (imu_i2c/D-4); a model fills
// the parts it measures. Every instance binds every param, whatever its
// model (I3).
using Sample = bno055::Sample;

/// The live settings of the fusion on the controller (imu_i2c/D-50), for
/// models without on-chip fusion.
struct FusionParams {
    float gain = 0.5F;
    float accel_rejection_deg = 10.0F; ///< 0 = off
};

struct State : bno055::State {
    mpu6050::Params mpu6050;
    FusionParams fusion;
    /// The divisors of the published gyro and accel. A model that fuses on the
    /// controller applies them to its fusion input too (imu_i2c/D-49).
    AxisDivisors gyro_divisors, accel_divisors;
    bool bind(core::InstanceContext &ctx);
};

/// The `model` param's values (imu.i2c.yaml).
enum class ModelId : uint8_t { Bno055 = 0, Mpu6050 = 1 };

/// The timing of the tick that reads: `core_os::nowUs()` just before the read
/// and the loop's configured period.
struct TickInfo {
    int64_t now_us = 0;
    uint32_t period_us = 0;
};

/// What one tick's read produced (imu_i2c I3).
struct [[nodiscard]] ReadOutcome {
    enum class Kind : uint8_t {
        Fresh,     ///< a new sample: publish it
        NoNewData, ///< no new sample yet: keep the last one, valid and count unchanged, age advancing
        NotReady,  ///< the sensor isn't measuring (a reinit or its settle): valid false, no ReadFailed
        Failed,    ///< the transfer failed: valid false and ReadFailed raised
    };
    Kind kind = Kind::Fresh;
    core_os::Err err = 0; ///< the bus error for Failed
    /// For Fresh, when the sensor measured the sample; unset, the midpoint of the read.
    std::optional<int64_t> sample_us{};

    static ReadOutcome fresh() { return {}; }
    static ReadOutcome freshAt(int64_t sample_us) { return {.kind = Kind::Fresh, .sample_us = sample_us}; }
    static ReadOutcome noNewData() { return {.kind = Kind::NoNewData}; }
    static ReadOutcome notReady() { return {.kind = Kind::NotReady}; }
    static ReadOutcome failed(core_os::Err err) { return {.kind = Kind::Failed, .err = err}; }
    /// Fresh on success, Failed with `err` otherwise.
    static ReadOutcome fromErr(core_os::Err err) { return err ? failed(err) : fresh(); }
};

/// Where a model's init failed: the `InitFailed` stage and its arg1 (the
/// MPU6050's WHO_AM_I value in stage 5, its sample rate in Hz in stage 7; 0
/// otherwise).
struct InitFailure {
    uint32_t stage = 0;
    uint32_t arg1 = 0;
};

/// One sensor model of `imu.i2c` (imu_i2c/D-27). The module builds it once in
/// `start()` from the `model` param and keeps the shared parts: the bus
/// client, `SampleStatus`, the divisors, publishing and `ReadFailed`. No call
/// allocates.
class Model {
public:
    virtual ~Model() = default;
    /// The most one regular tick transfers at the loop's period, for the bus's
    /// budget. The module sets it again when the period changes (imu_i2c/D-62).
    virtual mod_bus::RegisterBudget budget(uint32_t period_us) const = 0;
    /// Whether the sensor can answer at this 7-bit address.
    virtual bool addressValid(uint8_t address) const = 0;
    /// The start sequence's init: brings the sensor up and, on failure, sets
    /// `failure` to the `InitFailed` stage of the step that failed and its arg1.
    [[nodiscard]] virtual core_os::Err init(InitFailure &failure) = 0;
    /// Whether the tick reads a sample; false while the sensor doesn't
    /// measure (BNO055 CONFIG mode).
    virtual bool sampling() const = 0;
    /// The tick's read. On `Fresh`, `out` holds the sample, already offset
    /// by the model's calibration params; the module applies the divisors to
    /// every field and publishes it.
    virtual ReadOutcome readSample(const TickInfo &tick, Sample &out) = 0;
    /// The published `available` bits for the sensor's current state.
    virtual uint16_t availability() const = 0;
    /// Runs the model's paused action `id`.
    virtual core::Status runAction(uint16_t id, const core::ActionArgs &in, core::ActionOut &out) = 0;
};

/// Builds the model for a `model` value over `device`, sharing `state` and
/// reporting its diagnostics as `instance`; nullptr for an unknown value.
/// Called once in `start()` (setup allocation).
Model *makeModel(uint8_t model, uint8_t instance, mod_bus::RegisterDevice &device, State &state);

} // namespace mod_imu_i2c
