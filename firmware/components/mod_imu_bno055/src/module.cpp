#include "mod_imu_bno055/modules.hpp"
#include "mod_imu_bno055/divisors.hpp"
#include "mod_imu_bno055/driver.hpp"
#include "mod_bus/i2c_register_client.hpp"
#include "core_os/clock.hpp"
#include "core_os/diag_sink.hpp"
#include "drivelink/protocol/gen/type_imu_i2c.hpp"
#include <array>
#include <cmath>

namespace mod_imu_bno055 {
namespace {
namespace defs = drivelink::protocol::defs;
namespace d = defs::imu_i2c;
namespace codes = defs::diag::codes::imu_i2c;
constexpr uint32_t kBus = 2, kInit = 3, kRestore = 4;
enum class ModelId : uint8_t { Bno055 = 0 }; // the `model` param's values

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
            !ctx.bindParam(d::kAddress, &m_address) || !ctx.bindParam(d::kModel, &m_model) || !bindAxisDivisors(ctx, kDivisors, m_divisors) ||
            !ctx.bindParam(d::kCalibrationTemperatureScale, &m_temperature_scale)) {
            return false;
        }
        auto *bus = mod_bus::resolveI2cRegisters(ctx, d::kBus);
        if (!bus) {
            ctx.fail(kBus, -1, m_address);
            return false;
        }
        m_bus.bind(*bus, m_address);
        // A retry after recovery reestablishes CONFIG first: a failed write may have reached the sensor.
        const auto started = mod_bus::startRegisterClient(*bus, m_address, kSampleBytes, kBus,
            [this](uint32_t &stage) { return initializeSensor(stage); });
        if (!started) {
            if (started.stage == kBus) { // init reports kInit or kRestore, never kBus
                ctx.fail(kBus, started.err, m_address);
            } else {
                ctx.fail(started.stage, started.err);
            }
            return false;
        }
        m_state.actual_mode = m_driver.mode();
        return true;
    }
    void tick(const core::TickContext &) override {
        auto &status = m_state.status;
        const auto before = core_os::nowUs();
        status.age(before);
        if (m_driver.mode() == 0) { status.valid = false; status.available = 0; return; }
        Sample sample;
        const auto err = m_driver.readSample(sample);
        m_state.actual_mode = m_driver.mode();
        status.available = modeAvailability(m_state.actual_mode);
        if (err) {
            status.readFailed(core_os::nowUs(), codes::kReadFailed, m_instance);
        } else {
            const auto sample_us = SampleStatus::readMidpointUs(before, core_os::nowUs());
            applyAxisDivisors(kDivisors, m_divisors, sample);
            sample.temperature = static_cast<int32_t>(std::lround(
                static_cast<float>(sample.temperature) / m_temperature_scale));
            m_state.publish(sample, sample_us);
            SampleStatus::readSucceeded(codes::kReadFailed, m_instance);
        }
    }
    core::Status runAction(uint16_t id, const core::ActionArgs &in, core::ActionOut &out) override {
        Calibration cal;
        core_os::Err err = 0;
        if (id == kCalibrationWrite) {
            if (!decodeCalibration(in.blob, cal)) { return badCalibration(); }
            calibrationUpdates(cal, out);
            return {};
        }
        if (id == kCalibrationRead) {
            err = m_driver.readCalibration(cal);
            if (!err) {
                if (!encodeCalibration(cal, {out.blob.data(), kCalibrationBlobBytes})) { return badCalibration(); }
                out.blob_size = kCalibrationBlobBytes; calibrationUpdates(cal, out);
            }
        } else if (id == kCalibrationApply) {
            if (!m_state.staged.valid) { return badCalibration(); }
            err = m_driver.applyCalibration(m_state.staged);
        } else if (id == kSetMode) {
            if (in.values[0] > 12) { return badCalibration(); }
            err = m_driver.setMode(static_cast<uint8_t>(in.values[0]));
        } else { return core::Status::fail(core::Result::InvalidArgument, core::Detail::UnknownRef); }
        m_state.actual_mode = m_driver.mode();
        m_state.status.available = modeAvailability(m_state.actual_mode);
        m_state.status.invalidate(core_os::nowUs());
        if (err) {
            core_os::reportDiag(codes::kActionFailed, err, id, m_driver.mode(), m_instance);
            return core::Status::fail(core::Result::Fault, core::Detail::BadValue);
        }
        return {};
    }
private:
    core_os::Err initializeSensor(uint32_t &stage) {
        stage = kInit;
        auto err = m_driver.init();
        if (err) { return err; }
        if (m_state.staged.valid && (err = m_driver.applyCalibration(m_state.staged))) {
            stage = kRestore;
            return err;
        }
        return m_driver.setMode(m_state.startup_mode);
    }

    State m_state;
    std::array<AxisDivisors, kDivisors.size()> m_divisors{};
    float m_temperature_scale{};
    uint32_t m_bus_ref = 0;
    uint8_t m_instance = 255;
    uint8_t m_address = 0;
    ModelId m_model = ModelId::Bno055;
    mod_bus::I2cRegisterClient m_bus;
    Driver m_driver{m_bus};
};
core::Instance *make(const core::InstanceConfig &) { return new Imu; }
}
const core::ModuleType kType{d::kDesc, make};
} // namespace mod_imu_bno055
