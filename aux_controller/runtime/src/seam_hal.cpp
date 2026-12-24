#include "drivelink/aux_runtime/seam_hal.hpp"

#include "drivelink/aux_common/hal_math.hpp"
#include "pin_drive/pin_drive.hpp"

namespace drivelink::aux_runtime {
namespace {

namespace ac = drivelink::aux_common;
namespace wire = drivelink::protocol::aux_link;

/// A failure the seam reported without a code still refuses the open.
core_os::Err orFailure(core_os::Err err) { return err != core_os::kOk ? err : -1; }

/// Set a channel pin's resolved level, if its MCU has levels.
core_os::Err setDrive(uint8_t pin, const drivelink::hwcaps::DriveLevelDesc *level)
{
    return level != nullptr ? pin_drive::set(pin, *level) : core_os::kOk;
}

} // namespace

void SeamHal::refused(BoardIo::Channel kind, uint8_t channel, const wire::ChannelConfig &config, core_os::Err err,
                      std::initializer_list<uint8_t> pins)
{
    releasePins(pins);
    m_io.openRefused(kind, channel, config, err);
    m_open_failures.fetch_add(1, std::memory_order_relaxed);
}

bool SeamHal::motorOpen(uint8_t channel, const ac::ResolvedChannel &resolved)
{
    if (channel >= kChannels) {
        return false;
    }
    MotorSlot &slot = m_motors[channel];
    const auto &cfg = resolved.config.motor;
    // Forced low while the backend sets up, then released at a zero duty:
    // PWM low until the first nonzero write.
    core_os::Err err = core_os::kOk;
    slot.output.reset(); // like S3Hal's emplace: the old channel goes before the new one opens
    slot.output = mod_motor::hw::openPwmDir(resolved.pins[0].unit, cfg.pwm_pin, cfg.dir_pin, cfg.pwm_freq_hz, err);
    slot.pwm_pin = cfg.pwm_pin;
    slot.dir_pin = cfg.dir_pin;
    if (!slot.output) {
        err = orFailure(err);
    }
    if (err == core_os::kOk) {
        err = slot.output->write(0.0f);
    }
    if (err == core_os::kOk) {
        err = setDrive(cfg.pwm_pin, resolved.drives[0]);
    }
    if (err == core_os::kOk) {
        err = setDrive(cfg.dir_pin, resolved.drives[1]);
    }
    if (err == core_os::kOk) {
        err = slot.output->releaseForce();
    }
    if (err != core_os::kOk) {
        slot.output.reset();
        refused(BoardIo::Channel::Motor, channel, resolved.config, err, {cfg.pwm_pin, cfg.dir_pin});
        return false;
    }
    return true;
}

void SeamHal::motorWrite(uint8_t channel, uint16_t magnitude, bool reverse)
{
    if (channel < kChannels && m_motors[channel].output) {
        countError(m_motors[channel].output->write(ac::motorDuty(magnitude, reverse)));
    }
}

void SeamHal::motorClose(uint8_t channel)
{
    if (channel >= kChannels || !m_motors[channel].output) {
        return;
    }
    MotorSlot &slot = m_motors[channel];
    (void)slot.output->forceLow();
    slot.output.reset(); // forces low and frees the PWM channel: the pin floats, DIR stays driven
    releasePins({slot.pwm_pin, slot.dir_pin});
}

bool SeamHal::encoderOpen(uint8_t channel, const ac::ResolvedChannel &resolved)
{
    if (channel >= kChannels) {
        return false;
    }
    EncoderSlot &slot = m_encoders[channel];
    const auto &cfg = resolved.config.encoder;
    // A closed loop's encoder pins follow its PWM and DIR pins.
    const bool closed = resolved.config.cls == wire::ChannelClass::ClosedLoop;
    const auto &counter = resolved.pins[closed ? 2 : 0];
    core_os::Err err = core_os::kOk;
    slot.counter.reset();
    slot.counter = mod_motor::hw::openQuadrature(counter.unit, cfg.pin_a, cfg.pin_b, cfg.pullup, cfg.glitch_ns, err);
    slot.pin_a = cfg.pin_a;
    slot.pin_b = cfg.pin_b;
    slot.last = 0;
    if (!slot.counter) {
        err = orFailure(err);
    }
    if (err == core_os::kOk) {
        mod_motor::hw::QuadratureSample sample;
        err = slot.counter->read(sample);
        if (err == core_os::kOk) {
            slot.last = sample.count;
        }
    }
    if (err != core_os::kOk) {
        slot.counter.reset();
        refused(BoardIo::Channel::Encoder, channel, resolved.config, err, {cfg.pin_a, cfg.pin_b});
        return false;
    }
    return true;
}

int32_t SeamHal::encoderRead(uint8_t channel)
{
    int32_t count = 0;
    (void)encoderSample(channel, count);
    return count; // raw encoder telemetry repeats the last successful count
}

bool SeamHal::encoderSample(uint8_t channel, int32_t &count)
{
    if (channel >= kChannels || !m_encoders[channel].counter) {
        return false;
    }
    EncoderSlot &slot = m_encoders[channel];
    mod_motor::hw::QuadratureSample sample;
    sample.count = slot.last;
    const core_os::Err err = slot.counter->read(sample);
    countError(err);
    if (err == core_os::kOk) {
        slot.last = sample.count;
    }
    count = slot.last;
    return err == core_os::kOk;
}

void SeamHal::encoderClose(uint8_t channel)
{
    if (channel >= kChannels || !m_encoders[channel].counter) {
        return;
    }
    EncoderSlot &slot = m_encoders[channel];
    slot.counter.reset();
    releasePins({slot.pin_a, slot.pin_b});
}

bool SeamHal::servoOpen(uint8_t channel, const ac::ResolvedChannel &resolved)
{
    if (channel >= kChannels) {
        return false;
    }
    ServoSlot &slot = m_servos[channel];
    const auto &cfg = resolved.config.servo;
    // The plan's channel and timer (its frequency slot) for the pin; the
    // output starts stopped (low).
    core_os::Err err = core_os::kOk;
    slot.output.reset();
    slot.output =
        mod_servo::hw::openServoPwm(resolved.pins[0].unit, resolved.pins[0].sub_unit, cfg.pwm_pin, cfg.pwm_freq_hz, err);
    slot.pin = cfg.pwm_pin;
    slot.freq_hz = cfg.pwm_freq_hz;
    err = slot.output ? setDrive(cfg.pwm_pin, resolved.drives[0]) : orFailure(err);
    if (err != core_os::kOk) {
        slot.output.reset();
        refused(BoardIo::Channel::Servo, channel, resolved.config, err, {cfg.pwm_pin});
        return false;
    }
    return true;
}

void SeamHal::servoWrite(uint8_t channel, uint16_t pulse_us)
{
    if (channel >= kChannels || !m_servos[channel].output) {
        return;
    }
    ServoSlot &slot = m_servos[channel];
    if (pulse_us == 0) {
        countError(slot.output->stop());
    } else {
        countError(
            slot.output->writeDuty(ac::servoDutyTicks(pulse_us, slot.freq_hz, slot.output->resolutionBits())));
    }
}

void SeamHal::servoClose(uint8_t channel)
{
    if (channel >= kChannels || !m_servos[channel].output) {
        return;
    }
    ServoSlot &slot = m_servos[channel];
    (void)slot.output->stop();
    slot.output.reset(); // stops the pulses and releases the channel and timer
    releasePins({slot.pin});
}

void SeamHal::setDriverEnable(bool on) { countError(m_io.setDriverEnable(on)); }

void SeamHal::setPinDrive(uint8_t pin, const drivelink::hwcaps::DriveLevelDesc &level)
{
    countError(pin_drive::set(pin, level));
}

uint8_t SeamHal::readStraps() { return m_io.readStraps(); }

} // namespace drivelink::aux_runtime
