#pragma once

// The module types a main-controller target offers: the ESP32-S3 and the
// STM32H723 register the same list. A component of its own, because `core`
// can't depend on the modules (code duplication D-48).

#include <array>

#include "core/module_type.hpp"

namespace module_catalog {

/// The module types the core can instantiate, in registration order. Each
/// desc must be its generated `kTypeTable` entry (`core::startCore()` checks).
/// Defined in one source, so that no translation unit pays for an inline
/// variable's guard.
extern const std::array<const core::ModuleType *, 16> kModuleTypes;

} // namespace module_catalog
