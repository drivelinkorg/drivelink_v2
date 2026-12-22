#include "f411_board_io.hpp"

#include "board_pins.hpp"

#include <array>
#include <cstdio>

#include "stm32_device.h"
#include "stm32_gpio/gpio.hpp"

namespace aux_f411 {
namespace {

namespace ac = drivelink::aux_common;

} // namespace

void F411BoardIo::init() { m_straps = initBoardPins(m_board.board); }

core_os::Err F411BoardIo::setDriverEnable(bool on)
{
    const uint8_t pin = m_board.board.driver_enable_pin;
    if (pin != ac::kNoPin) {
        stm32_gpio::write(stm32_gpio::fromCode(pin), on);
    }
    return core_os::kOk;
}

void F411BoardIo::releasePin(uint8_t pin) { stm32_gpio::setAnalog(stm32_gpio::fromCode(pin)); }

void F411BoardIo::openRefused(Channel kind, uint8_t channel, const drivelink::protocol::aux_link::ChannelConfig &config,
                              core_os::Err err)
{
    std::array<char, 96> line{};
    switch (kind) {
    case Channel::Motor:
        (void)std::snprintf(line.data(), line.size(), "aux hal: motor %u (PWM 0x%02x, DIR 0x%02x, %lu Hz) refused: err=%ld",
                            channel, config.motor.pwm_pin, config.motor.dir_pin,
                            static_cast<unsigned long>(config.motor.pwm_freq_hz), static_cast<long>(err));
        break;
    case Channel::Encoder:
        (void)std::snprintf(line.data(), line.size(), "aux hal: encoder %u (A 0x%02x, B 0x%02x) refused: err=%ld",
                            channel, config.encoder.pin_a, config.encoder.pin_b, static_cast<long>(err));
        break;
    case Channel::Servo:
        (void)std::snprintf(line.data(), line.size(), "aux hal: servo %u (PWM 0x%02x, %u Hz) refused: err=%ld", channel,
                            config.servo.pwm_pin, config.servo.pwm_freq_hz, static_cast<long>(err));
        break;
    }
    // The link task calls this at START: it never waits for the console.
    m_sink.writeLineNoWait(line.data());
}

} // namespace aux_f411
