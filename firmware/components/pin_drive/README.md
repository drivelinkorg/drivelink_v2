# Pin drive interface

One call, `pin_drive::set(pin, level)`
([`pin_drive.hpp`](include/pin_drive/pin_drive.hpp)), sets the output drive of a pin. The
drive belongs to the pin, whatever peripheral uses it, so every module uses this one call:
after it opens its hardware, on a live change, and after a reopen
([design](../../../plans/pin_drive/design.md#5-applying-a-level)).

| Platform | Implementation |
|---|---|
| STM32 | [`pin_drive_stm32.cpp`](../../platforms/stm32/module_adapters/src/pin_drive_stm32.cpp) writes OSPEEDR and turns the I/O compensation cell on for a level that needs it |
| ESP-IDF | [`pin_drive_idf.cpp`](../../platforms/esp_idf/module_adapters_idf/src/pin_drive_idf.cpp) calls `gpio_set_drive_capability()` |
| vdev | [`pin_drive_sim.cpp`](../../../host/vdev/src/pin_drive_sim.cpp) records the level per pin |
| Native tests | [`fake_pin_drive.cpp`](../../test/native/tests/fake_pin_drive.cpp) records every call |

- The level is an entry of the MCU's `hwcaps` table
  ([drive levels](../../../hwcaps/README.md)). `set()` never resolves `auto` or checks a
  pin's limit. A module uses [`core::PinDrives`](../core/include/core/pin_drive.hpp), which does.
- A change affects no other property of the pin. A frame on the wire at that moment may see
  an edge at either level. The settings change only while disarmed, and the buses check
  every frame.
