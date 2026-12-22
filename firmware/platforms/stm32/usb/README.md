# STM32 USB (`drivelink_stm32_usb`, `drivelink_stm32_usb_cdc`)

- `drivelink_stm32_usb` is `UsbLifecycle`, the connection lifecycle state machine
  of the STM32 USB device targets. It has no CMSIS, RTOS or TinyUSB dependency
  and builds natively in `firmware/test/native/`.
- `drivelink_stm32_usb_cdc` is `UsbCdc`, the USB CDC device transport over it
  (see [UsbCdc](#usbcdc)). It builds only for a target.

## Source map

| File | Holds |
|---|---|
| [`usb_lifecycle.hpp`](include/stm32_usb/usb_lifecycle.hpp) | `UsbLifecycle` |
| [`usb_cdc.hpp`](include/stm32_usb/usb_cdc.hpp) | `startUsbCdc()`, `usbCdcStats()`, `usbStackFreeBytes()` |
| [`string_descriptor.hpp`](include/stm32_usb/string_descriptor.hpp) | Bounds-checked string descriptor encoders, pure |
| [`usb_descriptors.cpp`](src/usb_descriptors.cpp) | The descriptors every target shares |
| `src/family/<family>/usb_family.hpp` | Core, power, clock and IRQ of one MCU family |

## States

| State | Token parity | Permitted I/O |
|---|---|---|
| `Unconfigured` | Even | No Link I/O |
| `Configuring` | Even | USB control traffic only (`SET_CONFIGURATION` / endpoints opening) |
| `Active` | Odd | Link RX and TX permitted for the published generation |
| `Invalidated` | Even | Reject old I/O immediately |
| `Restarting` | Even | Disconnect, clear hardware/software state, reinitialize |

## Ownership and Ordering

- A single lock-free `std::atomic<uint32_t>` stores the 27-bit monotonic
  generation, `LifecycleState`, the `restart_requested` flag and the
  `endpoints_potentially_active` flag.
- Any bus reset, unplug, unmount, suspend outside an idle unconfigured bus, or
  TinyUSB event-queue overflow immediately advances the generation and moves to
  `Invalidated` (`Restarting` stays `Restarting`), so `connection()` is even and
  `isOpen()` returns `false`.
- `onSuspend()` ignores suspend only when `Unconfigured` with no hardware address
  and no endpoint/control activity (hostless boot). A suspend during
  `Configuring` or `Active` always invalidates and schedules a controller
  disconnect/restart.
- `tryPublish()` moves `Configuring` to `Active` only when CDC is ready, a
  hardware address is assigned, no restart is pending, and the generation still
  matches the one captured at `onMounted()`.
- `LossCallback` notifies the upper layers whenever an active or configuring
  session is lost. The target's safety path uses it (multi_controller/D-36).

## UsbCdc

`stm32_usb::startUsbCdc()` starts the one USB CDC controller of the running image
and returns it as a `drivelink::link::ByteTransport`; `usbCdcStats()` and
`usbStackFreeBytes()` report on it.

- Its `usb_cdc` task (3072 B stack, `stm32_core_os::priority::kUsb`) owns
  enumeration and restarts.
- A restart disables the OTG interrupt, tears tinyusb down, un-gates `PCGCCTL`,
  resets the core and keeps the bus disconnected for at least 30 ms.
- It observes bus events in the OTG interrupt handler and in tinyusb's
  `dcd_event_handler`.

`DRIVELINK_STM32_FAMILY` picks the family part:

| Family | Core | Power | Clock and reset | IRQ |
|---|---|---|---|---|
| `h7` | OTG_HS (USB1) in full-speed mode on its internal FS PHY | `PWR_CR3.USB33DEN`, wait for `USB33RDY` | `AHB1ENR`/`AHB1RSTR` `USB1OTGHS` | `OTG_HS_IRQn`, `OTG_HS_IRQHandler` |
| `f4` | OTG_FS, VBUS sensing off (`CFG_TUD_VBUS_DETECT_HW` 0) | none | `AHB2ENR`/`AHB2RSTR` `OTGFS` | `OTG_FS_IRQn`, `OTG_FS_IRQHandler` |

D- and D+ are PA11 and PA12 (AF10) on both.

### What the target provides

- Its tinyusb library (`drivelink_stm32_tinyusb_library()`), named in
  `DRIVELINK_STM32_USB_TINYUSB` before adding this directory.
- The link option `-Wl,--wrap=dcd_event_handler`.
- `core_os::deviceIdentity()`.
- `config/usb_identity.h`: `DRIVELINK_USB_VID`, `DRIVELINK_USB_PID`,
  `DRIVELINK_USB_PRODUCT`.
- `tusb_config.h`, which includes the shared
  [`drivelink_tusb_config.h`](../config/drivelink_tusb_config.h).

### Descriptors

- One CDC ACM interface, manufacturer "DriveLink", the device ID in hex as the
  serial number.
- They build into the executable that links `drivelink_stm32_usb_cdc`, because
  tinyusb calls them.
- Strings hold up to 63 UTF-16LE characters, enforced by `static_assert` on
  `DRIVELINK_USB_PRODUCT`.

## Tests

`firmware/test/native/tests/test_usb_lifecycle.cpp`: the lifecycle.
