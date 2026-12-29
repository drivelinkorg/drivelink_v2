#pragma once

// Every rule that vdev's hardware models follow, with the source it was read from. Each has a
// test named after its id in host/test/test_vdev_models.cpp, which also checks that none is missing.
//
// Paths are below firmware/platforms/: esp_idf/ for the S3 (ESP-IDF v5.5.2, whose files are named
// alone), stm32/ for the H723.
#include <array>
#include <string_view>

namespace vdev::models {

struct ModelRule {
    std::string_view id; ///< S3- or H723-, by board
    std::string_view rule;
    std::string_view source;
};

inline constexpr std::array kModelRules{
    // -- Motor
    ModelRule{"S3-MOTOR-UNIT", "MCPWM units 0 to 5, each with one owner: a taken one is ESP_ERR_INVALID_STATE",
              "motor_hal/src/mcpwm_pool.cpp"},
    ModelRule{"S3-MOTOR-REFUSE",
              "ESP_ERR_INVALID_ARG for another unit, a bad pin, PWM on the DIR pin, 0 Hz, more than 10 MHz, or a "
              "period of 65536 ticks of 10 MHz and more (below about 153 Hz)",
              "motor_hal/src/esp_motor.cpp, mcpwm_pool.cpp; mcpwm_timer.c"},
    ModelRule{"S3-MOTOR-TIMERS", "Every output has a timer of its own, so any two frequencies go together",
              "motor_hal/src/mcpwm_pool.cpp"},
    ModelRule{"S3-MOTOR-DUTY", "The duty is cut down to whole ticks of the period; the full period is 100 %",
              "motor_hal/src/esp_motor.cpp"},
    ModelRule{"S3-MOTOR-DIR", "DIR changes only with a duty of at least one tick: high for negative",
              "motor_hal/src/esp_motor.cpp"},
    ModelRule{"H723-MOTOR-UNIT",
              "The timer whose channel the PWM pin has; -16 when the channel is taken, or its timer is an encoder's, "
              "is reserved by the board (TIM5), or runs at another frequency",
              "stm32/tim/src/timer.cpp; stm32h723/app/main.cpp"},
    ModelRule{"H723-MOTOR-REFUSE",
              "-22 for a pin without a channel on the unit, a bad DIR pin, PWM on the DIR pin, or a frequency that no "
              "time base gives",
              "stm32/module_adapters/src/motor_hw_stm32.cpp; stm32/tim/src/timer.cpp"},
    ModelRule{"H723-MOTOR-DUTY", "The duty is rounded to whole counts of the period; the full period is 100 %",
              "stm32/tim/src/tim_math.cpp"},
    ModelRule{"H723-MOTOR-DIR", "DIR changes with every duty but zero, also one that rounds to no count",
              "stm32/module_adapters/src/motor_hw_stm32.cpp"},
    ModelRule{"S3-MOTOR-FORCE",
              "Created forced low; a force holds whatever is written, and never undoes another output's",
              "motor_hal/src/mcpwm_pool.cpp, esp_motor.cpp"},
    ModelRule{"H723-MOTOR-FORCE",
              "Created forced low; a force holds whatever is written, and never undoes another output's",
              "stm32/tim/src/timer.cpp"},
    // -- Encoder
    ModelRule{"S3-ENCODER-UNIT", "PCNT units 0 to 3, each with one owner: a taken one is ESP_ERR_INVALID_STATE",
              "rotary_encoder_hal/src/pcnt_pool.cpp"},
    ModelRule{"S3-ENCODER-REFUSE",
              "ESP_ERR_INVALID_ARG for another unit, a bad pin, the same pin twice, or a filter of more than 1023 "
              "ticks of 80 MHz",
              "rotary_encoder_hal/src/encoder.cpp, pcnt_pool.cpp; pulse_cnt.c"},
    ModelRule{"S3-ENCODER-COUNT", "Counts in 32 bits, from 0 at the open", "rotary_encoder_hal/src/pcnt_pool.cpp"},
    ModelRule{"S3-ENCODER-FILTER", "Takes every filter length up to 10 us as asked",
              "rotary_encoder_hal/src/pcnt_pool.cpp; pulse_cnt.c"},
    ModelRule{"H723-ENCODER-UNIT", "The encoder has its timer to itself: -16 when anything else is on it",
              "stm32/tim/src/timer.cpp"},
    ModelRule{"H723-ENCODER-REFUSE",
              "-22 unless the pins are the unit's channels 1 and 2, in either order (A on channel 2 counts the same way)",
              "stm32/module_adapters/src/motor_hw_stm32.cpp"},
    ModelRule{"H723-ENCODER-COUNT",
              "A 16-bit timer is extended at each read, so more than 32767 counts between two reads go wrong; TIM2 "
              "counts in 32 bits",
              "stm32/tim/src/timer.cpp; tim_units_h72x.cpp"},
    ModelRule{"H723-ENCODER-FILTER", "A filter longer than 3733 ns is cut down to that and says so",
              "stm32/tim/src/tim_math.cpp"},
    // -- Servo
    ModelRule{"S3-SERVO-UNIT",
              "LEDC channels 0 to 7 on frequency timers 0 to 3. ESP_ERR_INVALID_STATE for a taken channel or a timer "
              "that runs at another frequency",
              "servo_hal/src/ledc_pool.cpp"},
    ModelRule{"S3-SERVO-REFUSE",
              "ESP_ERR_INVALID_ARG for another channel or timer, a bad pin, one that a servo has, or a frequency "
              "outside 50 to 333 Hz",
              "servo_hal/src/ledc_pool.cpp"},
    ModelRule{"S3-SERVO-DUTY", "14 bits; more is ESP_ERR_INVALID_ARG", "servo_hal/src/esp_servo.cpp"},
    ModelRule{"H723-SERVO-UNIT",
              "A servo is a timer channel like a motor's, from the same table, so both share a timer at one frequency",
              "stm32/module_adapters/src/servo_hw_stm32.cpp"},
    ModelRule{"H723-SERVO-REFUSE", "-22 with an ledc_timer, or for a pin without a servo channel on the unit",
              "stm32/module_adapters/src/servo_hw_stm32.cpp"},
    ModelRule{"H723-SERVO-DUTY", "16 bits, scaled to whole counts of the timer's period",
              "stm32/module_adapters/src/servo_hw_stm32.cpp"},
    ModelRule{"S3-SERVO-STOP", "Created stopped; a write starts the pulses and stop() ends them",
              "servo_hal/src/ledc_pool.cpp, esp_servo.cpp"},
    ModelRule{"H723-SERVO-STOP", "Created stopped; a write starts the pulses and stop() ends them",
              "stm32/tim/src/timer.cpp"},
};

} // namespace vdev::models
