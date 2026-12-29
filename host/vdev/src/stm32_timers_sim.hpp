#pragma once

// The H723's timers for vdev: stm32_tim's PwmChannel and EncoderCounter without registers. The
// firmware's own motor and servo adapters (firmware/platforms/stm32/module_adapters) run on them.
#include <cstdint>

#include "pwm_output.hpp"

namespace vdev::models {

/// The signal of channel 1 to 4 of TIM`unit`.
const PwmOutput &stm32PwmOutput(uint8_t unit, uint8_t channel);

} // namespace vdev::models
