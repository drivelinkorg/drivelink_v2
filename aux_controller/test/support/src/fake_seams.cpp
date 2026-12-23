#include "aux_test/fake_seams.hpp"

#include <cstdio>
#include <memory>
#include <utility>

#include "mod_motor/hardware.hpp"
#include "mod_servo/hardware.hpp"
#include "pin_drive/pin_drive.hpp"

namespace aux_test {
namespace {

FakeSeams g_seams;

void record(std::string line) { g_seams.log.push_back(std::move(line)); }

std::string num(double v)
{
    char text[32];
    std::snprintf(text, sizeof text, "%g", v);
    return text;
}

class FakePwmDir final : public mod_motor::hw::PwmDirOutput {
public:
    explicit FakePwmDir(uint8_t unit) : m_name("pwm " + std::to_string(unit)) {}
    ~FakePwmDir() override { record(m_name + " destroy"); }
    core_os::Err write(float duty) override
    {
        record(m_name + " write " + num(duty));
        if (m_first) {
            m_first = false;
            return std::exchange(g_seams.fail_first_write, 0);
        }
        return g_seams.write_error;
    }
    core_os::Err forceLow() override
    {
        record(m_name + " forceLow");
        return 0;
    }
    core_os::Err releaseForce() override
    {
        record(m_name + " releaseForce");
        return std::exchange(g_seams.fail_release, 0);
    }

private:
    std::string m_name;
    bool m_first = true;
};

class FakeQuadrature final : public mod_motor::hw::QuadratureCounter {
public:
    explicit FakeQuadrature(uint8_t unit) : m_unit(unit) {}
    ~FakeQuadrature() override { record("quad " + std::to_string(m_unit) + " destroy"); }
    core_os::Err read(mod_motor::hw::QuadratureSample &sample) override
    {
        if (g_seams.read_error != 0) {
            return g_seams.read_error;
        }
        sample.count = g_seams.counts[m_unit % g_seams.counts.size()];
        return 0;
    }

private:
    uint8_t m_unit;
};

class FakeServo final : public mod_servo::hw::ServoOutput {
public:
    explicit FakeServo(uint8_t unit) : m_name("servo " + std::to_string(unit)) {}
    ~FakeServo() override { record(m_name + " destroy"); }
    core_os::Err writeDuty(uint32_t duty_ticks) override
    {
        record(m_name + " duty " + std::to_string(duty_ticks));
        return g_seams.write_error;
    }
    core_os::Err stop() override
    {
        record(m_name + " stop");
        return g_seams.write_error;
    }
    uint32_t resolutionBits() const override { return g_seams.servo_resolution_bits; }

private:
    std::string m_name;
};

} // namespace

std::vector<std::string> FakeSeams::take() { return std::exchange(log, {}); }

FakeSeams &fakeSeams() { return g_seams; }

void resetFakeSeams() { g_seams = FakeSeams{}; }

core_os::Err FakeBoardIo::setDriverEnable(bool on)
{
    record(std::string("io enable ") + (on ? "1" : "0"));
    if (enable_error == 0) {
        enable = on;
    }
    return enable_error;
}

void FakeBoardIo::releasePin(uint8_t pin) { record("io release " + std::to_string(pin)); }

void FakeBoardIo::openRefused(Channel kind, uint8_t channel, const drivelink::protocol::aux_link::ChannelConfig &,
                              core_os::Err err)
{
    const char *name = kind == Channel::Motor ? "motor" : kind == Channel::Encoder ? "encoder" : "servo";
    record(std::string("io refused ") + name + " " + std::to_string(channel) + " " + std::to_string(err));
}

} // namespace aux_test

namespace mod_motor::hw {

std::unique_ptr<PwmDirOutput> openPwmDir(uint8_t unit, uint8_t pwm_pin, uint8_t dir_pin, uint32_t pwm_freq_hz,
                                         core_os::Err &err)
{
    using aux_test::g_seams;
    aux_test::record("pwm " + std::to_string(unit) + " open " + std::to_string(pwm_pin) + " " +
                     std::to_string(dir_pin) + " " + std::to_string(pwm_freq_hz) + " forced");
    err = std::exchange(g_seams.fail_pwm_open, 0);
    if (err != 0) {
        aux_test::record("pwm " + std::to_string(unit) + " destroy");
        return nullptr;
    }
    return std::make_unique<aux_test::FakePwmDir>(unit);
}

std::unique_ptr<QuadratureCounter> openQuadrature(uint8_t unit, uint8_t pin_a, uint8_t pin_b, bool pullup,
                                                  uint16_t glitch_ns, core_os::Err &err)
{
    using aux_test::g_seams;
    aux_test::record("quad " + std::to_string(unit) + " open " + std::to_string(pin_a) + " " + std::to_string(pin_b) +
                     (pullup ? " pullup " : " nopull ") + std::to_string(glitch_ns));
    err = std::exchange(g_seams.fail_quadrature_open, 0);
    if (err != 0) {
        return nullptr;
    }
    return std::make_unique<aux_test::FakeQuadrature>(unit);
}

} // namespace mod_motor::hw

namespace mod_servo::hw {

std::unique_ptr<ServoOutput> openServoPwm(uint8_t unit, uint8_t ledc_timer, uint8_t pwm_pin, uint16_t pwm_freq_hz,
                                          core_os::Err &err)
{
    using aux_test::g_seams;
    aux_test::record("servo " + std::to_string(unit) + " open timer " + std::to_string(ledc_timer) + " pin " +
                     std::to_string(pwm_pin) + " " + std::to_string(pwm_freq_hz) + " stopped");
    err = std::exchange(g_seams.fail_servo_open, 0);
    if (err != 0) {
        return nullptr;
    }
    return std::make_unique<aux_test::FakeServo>(unit);
}

} // namespace mod_servo::hw

core_os::Err pin_drive::set(uint8_t pin, const drivelink::hwcaps::DriveLevelDesc &level)
{
    aux_test::fakeSeams().log.push_back("drive " + std::to_string(pin) + " " +
                                        std::to_string(static_cast<int>(level.level)));
    return aux_test::fakeSeams().drive_error;
}
