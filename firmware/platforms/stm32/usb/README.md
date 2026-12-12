# STM32 USB Lifecycle (`drivelink_stm32_usb`)

Platform-neutral USB connection lifecycle state machine for STM32 device
targets (`stm32h723`). Builds natively in `firmware/test/native/` with zero
CMSIS, RTOS, or TinyUSB dependencies.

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
- `LossCallback` notifies upper layers (D-36 safety integration in M7c)
  whenever an active or configuring session is lost.
