#include "mod_imu_i2c/modules.hpp"
#include "mod_imu_i2c/divisors.hpp"
#include "mod_imu_i2c/model.hpp"
#include "mod_bus/i2c_register_client.hpp"
#include "core_os/clock.hpp"
#include "core_os/diag_sink.hpp"
#include "drivelink/protocol/gen/type_imu_i2c.hpp"
#include <array>
#include <cmath>
#include <memory>

namespace mod_imu_i2c {
namespace {
// InitFailed stage: bus reference, address claim or an address the model doesn't accept.
constexpr uint32_t kBus = 2;
namespace defs = drivelink::protocol::defs;
namespace d = defs::imu_i2c;
namespace codes = defs::diag::codes::imu_i2c;

// The live measurement divisors, in bind order (the temperature divisor is separate).
constexpr std::array<AxisDivisorRow<Sample>, 5> kDivisors{{
    {&Sample::gyro, {d::kCalibrationGyroScaleX, d::kCalibrationGyroScaleY, d::kCalibrationGyroScaleZ}},
    {&Sample::accel, {d::kCalibrationAccelScaleX, d::kCalibrationAccelScaleY, d::kCalibrationAccelScaleZ}},
    {&Sample::linear_accel, {d::kCalibrationLinearAccelScaleX, d::kCalibrationLinearAccelScaleY,
                             d::kCalibrationLinearAccelScaleZ}},
    {&Sample::gravity, {d::kCalibrationGravityScaleX, d::kCalibrationGravityScaleY, d::kCalibrationGravityScaleZ}},
    {&Sample::mag, {d::kCalibrationMagScaleX, d::kCalibrationMagScaleY, d::kCalibrationMagScaleZ}},
}};

class Imu final : public core::Instance {
public:
    bool start(core::InstanceContext &ctx) override {
        m_instance = ctx.instanceId();
        if (!m_state.bind(ctx) || !ctx.bindParam(d::kBus, &m_bus_ref) ||
            !ctx.bindParam(d::kAddress, &m_address) || !ctx.bindParam(d::kModel, &m_model_id) ||
            !bindAxisDivisors(ctx, kDivisors, m_divisors) ||
            !ctx.bindParam(d::kCalibrationTemperatureScale, &m_temperature_scale)) {
            return false;
        }
        const auto model = static_cast<uint8_t>(m_model_id);
        m_model.reset(makeModel(model, m_instance, m_bus, m_state));
        if (!m_model) { // the descriptor allows no other value: a programming guard
            ctx.fail(kBus, -1, model);
            return false;
        }
        if (!m_model->addressValid(m_address)) { // before any bus access (imu_i2c/D-28)
            ctx.fail(kBus, -1, m_address);
            return false;
        }
        auto *bus = mod_bus::resolveI2cRegisters(ctx, d::kBus);
        if (!bus) {
            ctx.fail(kBus, -1, m_address);
            return false;
        }
        m_bus.bind(*bus, m_address);
        const auto started = mod_bus::startRegisterClient(*bus, m_address, m_model->sampleBytes(), kBus,
            [this](uint32_t &stage) { return m_model->init(stage); });
        if (!started) {
            if (started.stage == kBus) { // a model's init never reports kBus
                ctx.fail(kBus, started.err, m_address);
            } else {
                ctx.fail(started.stage, started.err);
            }
            return false;
        }
        return true;
    }
    void tick(const core::TickContext &) override {
        auto &status = m_state.status;
        const auto before = core_os::nowUs();
        status.age(before);
        if (!m_model->sampling()) { status.valid = false; status.available = 0; return; }
        Sample sample;
        const auto err = m_model->readSample(sample);
        status.available = m_model->availability();
        if (err) {
            status.readFailed(core_os::nowUs(), codes::kReadFailed, m_instance);
        } else {
            const auto sample_us = SampleStatus::readMidpointUs(before, core_os::nowUs());
            applyAxisDivisors(kDivisors, m_divisors, sample);
            sample.temperature = static_cast<int32_t>(std::lround(
                static_cast<float>(sample.temperature) / m_temperature_scale));
            m_state.sample = sample;
            status.publish(m_model->sampling(), status.available, sample_us);
            SampleStatus::readSucceeded(codes::kReadFailed, m_instance);
        }
    }
    core::Status runAction(uint16_t id, const core::ActionArgs &in, core::ActionOut &out) override {
        return m_model->runAction(id, in, out);
    }
private:
    State m_state;
    std::array<AxisDivisors, kDivisors.size()> m_divisors{};
    float m_temperature_scale{};
    uint32_t m_bus_ref = 0;
    uint8_t m_instance = 255;
    uint8_t m_address = 0;
    ModelId m_model_id = ModelId::Bno055;
    mod_bus::I2cRegisterClient m_bus;
    std::unique_ptr<Model> m_model; // after m_bus and m_state, which it references
};
core::Instance *make(const core::InstanceConfig &) { return new Imu; }
}
const core::ModuleType kType{d::kDesc, make};
} // namespace mod_imu_i2c
