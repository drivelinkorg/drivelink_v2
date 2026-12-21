#pragma once

#include "core/core_config.hpp"

namespace target_stm32h723 {

/// The H723's part of CoreConfig (multi_controller/D-120): the board, what a frame can carry
/// and what the firmware allocates after Core.
core::CoreConfig coreConfig();

} // namespace target_stm32h723
