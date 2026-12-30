#include "mod_imu_i2c/bno055/model.hpp"
#include "mod_imu_i2c/mpu6050/model.hpp"

#include "core_os/clock.hpp"
#include "core_os/diag_sink.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/type_imu_i2c.hpp"

namespace mod_imu_i2c::bno055 {
namespace {
namespace codes = drivelink::protocol::defs::diag::codes::imu_i2c;
// InitFailed stages (imu_i2c design §4): 3 identity and config, 4 calibration restore.
constexpr uint32_t kInit = 3, kRestore = 4;
}

core_os::Err Bno055::init(InitFailure &failure)
{
    // A retry after recovery reestablishes CONFIG first: a failed write may have reached the sensor.
    auto &stage = failure.stage;
    stage = kInit;
    auto err = m_driver.init();
    if (err) { return err; }
    if (m_state.staged.valid && (err = m_driver.applyCalibration(m_state.staged))) {
        stage = kRestore;
        return err;
    }
    err = m_driver.setMode(m_state.startup_mode);
    m_state.actual_mode = m_driver.mode();
    return err;
}

ReadOutcome Bno055::readSample(const TickInfo &, Sample &out)
{
    const auto err = m_driver.readSample(out);
    m_state.actual_mode = m_driver.mode();
    return ReadOutcome::fromErr(err);
}

core::Status Bno055::runAction(uint16_t id, const core::ActionArgs &in, core::ActionOut &out)
{
    if (id == drivelink::protocol::defs::imu_i2c::kCalibrateGyroBias) {
        return core::Status::fail(core::Result::InvalidArgument, core::Detail::WrongModel); // imu_i2c/D-4, imu_i2c/D-33
    }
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

} // namespace mod_imu_i2c::bno055

namespace mod_imu_i2c {

Model *makeModel(uint8_t model, uint8_t instance, mod_bus::RegisterDevice &device, State &state)
{
    switch (static_cast<ModelId>(model)) {
    case ModelId::Bno055: return new bno055::Bno055(instance, device, state);
    case ModelId::Mpu6050: return new mpu6050::Mpu6050(instance, device, state);
    }
    return nullptr;
}

} // namespace mod_imu_i2c
