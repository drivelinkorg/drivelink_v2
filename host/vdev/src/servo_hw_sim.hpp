#pragma once

// The simulated servo hardware of the chosen board (README.md, "Models by board"). The module
// uses it through mod_servo/hardware.hpp; this header only shows the S3's pins.
#include <cstdint>

#include "pwm_output.hpp"

namespace vdev::models {

/// The signal of LEDC channel 0 to 7. On the H723 a servo is a timer channel
/// (stm32_timers_sim.hpp).
const PwmOutput &ledcOutput(uint8_t channel);

} // namespace vdev::models
