#pragma once

#include "drivelink/fixture/protocol.hpp"

#include <cstdint>

namespace drivelink::fixture::hw {

/// Run the full PWM (3 frequencies) and quadrature (2 rates) self-qualification loop.
/// Restores GP0..GP3 to Hi-Z input on return regardless of outcome.
SelfQualResponse runSelfQualification(uint32_t sys_clk_hz);

} // namespace drivelink::fixture::hw
