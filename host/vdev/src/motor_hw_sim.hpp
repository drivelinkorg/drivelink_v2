#pragma once

// The simulated motor and encoder hardware of the chosen board (README.md, "Models by board").
// The modules use it through mod_motor/hardware.hpp; this header only shows the S3's pins.
#include <cstdint>

#include "pwm_output.hpp"

namespace vdev::models {

/// The signal of MCPWM unit 0 to 5.
const PwmOutput &mcpwmOutput(uint8_t unit);

} // namespace vdev::models
