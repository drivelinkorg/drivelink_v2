#pragma once

#include <span>

#include "core/core_config.hpp"
#include "core/module_type.hpp"

namespace target_stm32h723 {

/// The H723's part of CoreConfig (D-120): the board, what a frame can carry
/// and what the firmware allocates after Core.
core::CoreConfig coreConfig();

/// The module types the H723 registers (D-117): pinless types only.
std::span<const core::ModuleType *const> moduleTypes();

} // namespace target_stm32h723
