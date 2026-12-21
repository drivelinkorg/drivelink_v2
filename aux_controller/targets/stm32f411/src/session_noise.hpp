#pragma once

// The session id's ADC noise (aux_controller/D-13): conversions of the temperature sensor
// (ADC1_IN18) and VREFINT (ADC1_IN17), whose low bits vary from boot to
// boot. ADC1 is powered only while sampling and gated again after.

#include <cstddef>
#include <cstdint>
#include <span>

namespace aux_f411 {

/// Fill `out` with conversions, alternating the two channels; returns how
/// many completed (each waits a bounded time). Call once TIM5's clock runs.
size_t sampleAdcNoise(std::span<uint16_t> out);

} // namespace aux_f411
