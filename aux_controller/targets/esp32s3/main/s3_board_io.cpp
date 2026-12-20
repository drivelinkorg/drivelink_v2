#include "s3_board_io.hpp"

#include "driver/gpio.h"
#include "esp_log.h"

namespace aux_s3 {
namespace {

const char *const TAG = "aux_hal";

namespace ac = drivelink::aux_common;

gpio_num_t gpio(uint8_t pin) { return static_cast<gpio_num_t>(pin); }

const char *errName(core_os::Err err) { return esp_err_to_name(static_cast<esp_err_t>(err)); }

} // namespace

esp_err_t S3BoardIo::init()
{
    const ac::Board &b = m_board.board;
    if (b.driver_enable_pin != ac::kNoPin) {
        const gpio_num_t en = gpio(b.driver_enable_pin);
        (void)gpio_set_level(en, 0); // before the pin becomes an output
        gpio_config_t cfg = {};
        cfg.pin_bit_mask = 1ULL << b.driver_enable_pin;
        cfg.mode = GPIO_MODE_OUTPUT;
        cfg.pull_up_en = GPIO_PULLUP_DISABLE;
        cfg.pull_down_en = GPIO_PULLDOWN_ENABLE;
        cfg.intr_type = GPIO_INTR_DISABLE;
        esp_err_t err = gpio_config(&cfg);
        if (err == ESP_OK) {
            err = gpio_set_level(en, 0);
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "driver enable GPIO %u: %s", b.driver_enable_pin, esp_err_to_name(err));
            return err;
        }
    }
    for (uint8_t pin : b.strap_pins) {
        gpio_config_t cfg = {};
        cfg.pin_bit_mask = 1ULL << pin;
        cfg.mode = GPIO_MODE_INPUT;
        cfg.pull_up_en = GPIO_PULLUP_DISABLE;
        cfg.pull_down_en = GPIO_PULLDOWN_ENABLE;
        cfg.intr_type = GPIO_INTR_DISABLE;
        const esp_err_t err = gpio_config(&cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "strap GPIO %u: %s", pin, esp_err_to_name(err));
            return err;
        }
    }
    return ESP_OK;
}

core_os::Err S3BoardIo::setDriverEnable(bool on)
{
    const uint8_t pin = m_board.board.driver_enable_pin;
    if (pin == ac::kNoPin) {
        return ESP_OK;
    }
    return gpio_set_level(gpio(pin), on ? 1U : 0U);
}

uint8_t S3BoardIo::readStraps()
{
    uint8_t levels = 0;
    size_t i = 0;
    for (uint8_t pin : m_board.board.strap_pins) {
        if (gpio_get_level(gpio(pin)) != 0) {
            levels = static_cast<uint8_t>(levels | (1U << i));
        }
        ++i;
    }
    return levels;
}

void S3BoardIo::releasePin(uint8_t pin)
{
    (void)gpio_reset_pin(gpio(pin));
    (void)gpio_pullup_dis(gpio(pin));
    (void)gpio_pulldown_en(gpio(pin));
}

void S3BoardIo::openRefused(Channel kind, uint8_t channel, const drivelink::protocol::aux_link::ChannelConfig &config,
                            core_os::Err err)
{
    switch (kind) {
    case Channel::Motor:
        ESP_LOGW(TAG, "motor %u (PWM %u, DIR %u, %lu Hz) refused: %s", channel, config.motor.pwm_pin,
                 config.motor.dir_pin, static_cast<unsigned long>(config.motor.pwm_freq_hz), errName(err));
        break;
    case Channel::Encoder:
        ESP_LOGW(TAG, "encoder %u (A %u, B %u) refused: %s", channel, config.encoder.pin_a, config.encoder.pin_b,
                 errName(err));
        break;
    case Channel::Servo:
        ESP_LOGW(TAG, "servo %u (PWM %u, %u Hz) refused: %s", channel, config.servo.pwm_pin,
                 config.servo.pwm_freq_hz, errName(err));
        break;
    }
}

} // namespace aux_s3
