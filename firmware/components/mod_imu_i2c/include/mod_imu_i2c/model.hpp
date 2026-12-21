#pragma once

#include <cstddef>
#include <cstdint>

#include "core/instance.hpp"
#include "core_os/types.hpp"
#include "mod_bus/i2c_register_client.hpp"
#include "mod_imu_i2c/bno055/state.hpp"

namespace mod_imu_i2c {

// The published sample and the signal state of type 48. They keep the
// BNO055's layout, which holds every signal of the type (imu_i2c/D-4); a model fills
// the parts it measures.
using Sample = bno055::Sample;
using State = bno055::State;

/// The `model` param's values (imu.i2c.yaml).
enum class ModelId : uint8_t { Bno055 = 0 };

/// One sensor model of `imu.i2c` (imu_i2c/D-27). The module builds it once in
/// `start()` from the `model` param and keeps the shared parts: the bus
/// client, `SampleStatus`, the divisors, publishing and `ReadFailed`. No call
/// allocates.
class Model {
public:
    virtual ~Model() = default;
    /// The bytes one tick reads, for the bus's per-tick budget.
    virtual size_t sampleBytes() const = 0;
    /// Whether the sensor can answer at this 7-bit address.
    virtual bool addressValid(uint8_t address) const = 0;
    /// The start sequence's init: brings the sensor up and, on failure, sets
    /// `stage` to the `InitFailed` stage of the step that failed.
    virtual core_os::Err init(uint32_t &stage) = 0;
    /// Whether the tick reads a sample; false while the sensor doesn't
    /// measure (BNO055 CONFIG mode).
    virtual bool sampling() const = 0;
    /// Reads one sample into `out`, which the module publishes on success.
    virtual core_os::Err readSample(Sample &out) = 0;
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
