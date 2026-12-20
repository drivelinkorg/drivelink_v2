#include "f411_board_io.hpp"

#include <array>
#include <cstdio>

#include "stm32_device.h"
#include "stm32_gpio/gpio.hpp"

namespace aux_f411 {
namespace {

namespace ac = drivelink::aux_common;

/// The strap pull-downs settle well within this many core cycles (a 40 kΩ
/// pull-down against the pin's few pF is under a microsecond).
constexpr uint32_t kStrapSettleSpins = 2000;

} // namespace

void F411BoardIo::init()
{
    const ac::Board &b = m_board.board;
    if (b.driver_enable_pin != ac::kNoPin) {
        stm32_gpio::setOutput(stm32_gpio::fromCode(b.driver_enable_pin), false);
    }
    for (const uint8_t pin : b.strap_pins) {
        stm32_gpio::enablePort(stm32_gpio::fromCode(pin));
        // An input with only its pull-down: setOpenDrain releases the line
        // (no drive), and reading it gives the strap.
        stm32_gpio::setOpenDrain(stm32_gpio::fromCode(pin), true, stm32_gpio::Pull::Down);
    }
    for (uint32_t i = 0; i < kStrapSettleSpins; ++i) {
        __NOP();
    }
    uint8_t levels = 0;
    size_t i = 0;
    for (const uint8_t pin : b.strap_pins) {
        if (stm32_gpio::read(stm32_gpio::fromCode(pin))) {
            levels = static_cast<uint8_t>(levels | (1U << i));
        }
        stm32_gpio::setAnalog(stm32_gpio::fromCode(pin));
        ++i;
    }
    m_straps = levels;
}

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
