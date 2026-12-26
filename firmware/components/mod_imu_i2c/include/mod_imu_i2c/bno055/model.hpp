#pragma once

#include "mod_imu_i2c/bno055/driver.hpp"
#include "mod_imu_i2c/model.hpp"

namespace mod_imu_i2c::bno055 {

/// The BNO055 model: 0x28 or 0x29, a 54-byte burst per tick, on-chip fusion,
/// calibration restore at start and the calibration and mode actions.
class Bno055 final : public Model {
public:
    Bno055(uint8_t instance, mod_bus::RegisterDevice &device, State &state)
        : m_state(state), m_driver(device), m_instance(instance) {}
    mod_bus::RegisterBudget budget(uint32_t) const override { return {.transfers = 1, .bytes = kSampleBytes}; }
    bool addressValid(uint8_t address) const override { return address == 0x28 || address == 0x29; }
    [[nodiscard]] core_os::Err init(InitFailure &failure) override;
    bool sampling() const override { return m_driver.mode() != 0; }
    ReadOutcome readSample(const TickInfo &tick, Sample &out) override;
    uint16_t availability() const override { return modeAvailability(m_state.actual_mode); }
    core::Status runAction(uint16_t id, const core::ActionArgs &in, core::ActionOut &out) override;

private:
    State &m_state;
    Driver m_driver;
    uint8_t m_instance;
};

} // namespace mod_imu_i2c::bno055
