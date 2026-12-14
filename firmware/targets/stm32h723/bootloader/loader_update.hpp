#pragma once

#include "fw_update/engine.hpp"
#include "stm32_boot/led_code.hpp"

namespace target_stm32h723 {

struct LoaderUpdate {
    /// The NOR answered and the engine ran. When false the loader decides
    /// from the vector table alone, as before M9a.
    bool engine_ran = false;
    fw_update::BootDecision decision;
};

/// Brings up the NOR, runs one boot's update work (install, rollback,
/// image check) and shuts the NOR bus down again. Runs before the startup
/// guard, on the reset clock (HSI 64 MHz).
LoaderUpdate runLoaderUpdate();

/// The LED code the loader holds at when it does not launch.
stm32_boot::LedCode holdLedCode(const LoaderUpdate& update);

}  // namespace target_stm32h723
