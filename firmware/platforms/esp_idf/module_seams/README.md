# Module hardware seams (header-only)

An ESP-IDF component with no sources: its include directories are the
hardware seams' own headers, where they stay, so a build can implement or
use the seams without the module components, which require DriveLink's
`core`:

| Header | Seam |
|---|---|
| `mod_motor/hardware.hpp` | `mod_motor::hw`: PWM+DIR outputs and quadrature counters |
| `mod_servo/hardware.hpp` | `mod_servo::hw`: RC servo outputs |
| `mod_aux_link/reset_line.hpp` | `mod_aux_link::hw`: an aux's NRST line |
| `pin_drive/pin_drive.hpp` | `pin_drive::set`: a pin's output drive |
| `core_os/types.hpp` | `core_os::Err` and the other types the seams use |

- Only those headers may be included through this component: the other
  headers in these directories belong to the modules and `core_os` and need
  their components.
- [module_adapters_idf](../module_adapters_idf/README.md) requires it for the
  backends, and the S3 aux controller
  ([aux_controller/runtime](../../../../aux_controller/runtime/README.md))
  for its Hal over the seams. DriveLink's S3 firmware build gets the same
  directories from the module components too.
