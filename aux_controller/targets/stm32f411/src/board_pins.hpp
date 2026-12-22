#pragma once

// The F411 board's own pins at boot, for the app (F411BoardIo) and the
// bootloader alike: the driver enable, the address straps and the LED.

#include <cstdint>

#include "drivelink/aux_common/board.hpp"
#include "stm32_gpio/gpio.hpp"

namespace aux_f411 {

/// The Black Pill's user LED: PC13, lit when driven low (WeAct schematic).
inline constexpr stm32_gpio::Pin kLed{2, 13};
inline constexpr bool kLedOn = false;

/// No crystal, PLL or voltage scale, or rates other than the plan's
/// (initClocks has fallen back to the HSI): blink the LED fast on the HSI
/// forever, with no USB or link and no watchdog reload, so the board shows
/// it is alive but stuck.
[[noreturn]] void clockFailureLoop();

/// The driver enable as a push-pull output, low (off); the straps read once
/// with their pull-downs (an unfitted strap reads 0), then released to
/// analog. Returns the strap levels (bit i: strap i). Call first thing at
/// boot.
uint8_t initBoardPins(const drivelink::aux_common::Board &board);

} // namespace aux_f411
