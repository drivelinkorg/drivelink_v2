# STM32 USB (`drivelink_stm32_usb`, `drivelink_stm32_usb_cdc`)

`drivelink_stm32_usb` is the platform-neutral USB connection lifecycle state
machine (`UsbLifecycle`) for STM32 device targets. It builds natively in
`firmware/test/native/` with zero CMSIS, RTOS, or TinyUSB dependencies.

`drivelink_stm32_usb_cdc` is `UsbCdc`, the USB CDC device transport over it
(see [UsbCdc](#usbcdc)); it builds only for a target.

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
  generation, `LifecycleState`, `restart_requested` flag, and
  `endpoints_potentially_active` flag.
- Any bus reset, unplug, unmount, suspend outside an idle unconfigured bus, or
  TinyUSB event-queue overflow immediately advances the generation and moves to
  `Invalidated` (so `connection()` is even and `isOpen()` returns `false`).
- `onSuspend()` ignores suspend only when `Unconfigured` with no hardware
  address and no endpoint/control activity (hostless boot). A suspend during
  `Configuring` or `Active` always invalidates and schedules a controller
  disconnect/restart.
- `tryPublish()` transitions `Configuring -> Active` only when CDC is ready, a
  hardware address is assigned, no restart is pending, and the generation still
  matches the generation captured at `onMounted()`.
- `LossCallback` notifies upper layers (multi_controller/D-36 safety integration in M7c)
  whenever an active or configuring session is lost.

## UsbCdc

`stm32_usb::startUsbCdc()` starts the one USB CDC controller of the running
image and returns it as a `drivelink::link::ByteTransport`; `usbCdcStats()`
and `usbStackFreeBytes()` report on it. Its `usb_cdc` task (3072 B stack,
`stm32_core_os::priority::kUsb`) owns enumeration and restarts: a restart
disables the OTG interrupt, tears tinyusb down, un-gates `PCGCCTL`, resets the
core and keeps the bus disconnected for at least 30 ms. It observes bus events
in the OTG interrupt handler and in tinyusb's `dcd_event_handler`.

The family part is `src/family/<family>/usb_family.hpp`, picked by
`DRIVELINK_STM32_FAMILY`:

| Family | Core | Power | Clock and reset | IRQ |
|---|---|---|---|---|
| `h7` | OTG_HS (USB1) in full-speed mode on its internal FS PHY | `PWR_CR3.USB33DEN`, wait for `USB33RDY` | `AHB1ENR`/`AHB1RSTR` `USB1OTGHS` | `OTG_HS_IRQn`, `OTG_HS_IRQHandler` |
| `f4` | OTG_FS, VBUS sensing off (`CFG_TUD_VBUS_DETECT_HW` 0) | none | `AHB2ENR`/`AHB2RSTR` `OTGFS` | `OTG_FS_IRQn`, `OTG_FS_IRQHandler` |

D- and D+ are PA11 and PA12 (AF10) on both. A target that builds it names its
tinyusb library (`drivelink_stm32_tinyusb_library()`) in
`DRIVELINK_STM32_USB_TINYUSB` before adding this directory, links
`-Wl,--wrap=dcd_event_handler`, and provides `core_os::deviceIdentity()`,
`config/usb_identity.h` (`DRIVELINK_USB_VID`, `DRIVELINK_USB_PID`,
`DRIVELINK_USB_PRODUCT`) and `tusb_config.h`, which includes the shared
`firmware/platforms/stm32/config/drivelink_tusb_config.h`. The descriptors
(`src/usb_descriptors.cpp`: one CDC ACM interface, manufacturer "DriveLink",
the device ID in hex as the serial number) are shared; they build into the
executable that links `drivelink_stm32_usb_cdc`, because tinyusb calls them.
String descriptors encode through the bounds-checked pure helpers in
`stm32_usb/string_descriptor.hpp` (up to 63 UTF-16LE characters, enforced by
`static_assert` on `DRIVELINK_USB_PRODUCT`).
