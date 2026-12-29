# module_catalog

The module types a main-controller target registers with the core, in one
list that the ESP32-S3 (`firmware/targets/esp32s3/main/main.cpp`), the
STM32H723 (`firmware/targets/stm32h723/app/main.cpp`) and vdev share.

```cpp
#include "module_catalog/module_types.hpp"

core::startCore(std::move(plan), config, module_catalog::kModuleTypes, errors);
```

- **The list.** `module_catalog::kModuleTypes`: 15 `core::ModuleType` pointers,
  in registration order. Each one's desc is its generated `defs::kTypeTable`
  entry; `core::startCore()` checks that before the core is built.
- **Placement.** One header and one source (`src/module_types.cpp`). The list
  lives beside `core` rather than in it because `core` must not depend on the
  module components (code_duplication/D-48). It is defined in its source, not as
  an inline variable, so no target pays for a guard variable.
- **Builds.** ESP-IDF as a component (`REQUIRES module_catalog`), natively as the
  `drivelink_module_catalog` library (added by
  `firmware/components/native.cmake`), and on the H723 as part of
  `drivelink_h723_modules`.
- **vdev** (`host/vdev/src/board_models.cpp`) registers this list and `bus.sim`.
- **Tests.** The [target manifest](../../../tools/handbook/target_types.yaml)
  feeds the generated platform reference and the expected IDs and order in
  `firmware/test/native/tests/test_module_catalog.cpp`.

A new module type that both targets offer joins this list (see
[adding a module](../../../docs/adding-a-module.md)).
