# `hwcaps` — Hardware Capabilities & Resource Checker

Pure C++20 static library (`drivelink::hwcaps`, CMake package `drivelink_hwcaps`)
shared by firmware, the host (`libdrivelink` solver), `vdev`, and aux targets.

## Constraints

- **Pure C++20** (`-std=c++20` without GNU extensions) with the
  [shared warnings](../docs/development.md#compiler-warnings-cmakedrivelinkwarningscmake).
- No ESP-IDF, FreeRTOS, HAL, or OS headers.
- No exceptions, no RTTI, and **zero heap allocations** in lookup and checker paths.
- Never hand-edit generated files under `hwcaps/include/drivelink/hwcaps/gen/`,
  `hwcaps/mcus/`, `hwcaps/boards/` or `docs/boards/`.

## Contents

- `defs/registry.yaml`: permanent `McuKind`, `BoardId`, and `LinkTransport` enums.
- `defs/mcus/*.yaml`: MCU definitions (`esp32s3` manual; `stm32h723vgtx` and
  `stm32f411ceux` parsed from `vendor/stm32_open_pin_data/`), each with its
  output [drive levels](#drive-levels).
- `defs/boards/*.yaml`: one board per registry `BoardId` (part, pin overlay with
  flags and labels, host link, LED, external flash). The generator emits
  `boards/board_*.cpp`, `gen/boards.hpp` (`kAllBoards`, `findBoard()`) and the
  pin tables in [`docs/boards/`](../docs/boards/README.md).
  - A board's `hash` is a CRC-32 over the registry, its MCU table and the board.
  - The loader refuses a key repeated in one mapping (a pin listed twice), and a
    `spi_slave` or `i2c_slave` link names its pins by role
    (`pins: {nss, sclk, mosi, miso}` or `{sda, scl}`), which must be exactly
    the `link_only` pins (`Board::link_pins`, `linkPin()`).
  - `link: {transport: <default>, uart: {tx, rx}}` names the default host link
    and the board's UART option (multi_controller/D-169): the S3 devkit is `uart`
    on GPIO43/44, the WeAct H723 `usb_cdc` with a UART option on PD8/PD9. A board
    without `uart` has no UART link (`link_tx_pin`/`link_rx_pin` are `kNoPin`).
- `include/drivelink/hwcaps/`:
  - `types.hpp`: `stm32Pin()`, `pin_flag`, `pin_group`, `PinFunction`, `PeripheralKind`, `PinAltFunc`, `PinDesc`, `PeripheralPool`, `DriveLevel` and the `DriveTable` types.
  - `mcu.hpp`: `Mcu` descriptor and lookup helpers (`findPin`, `findPool`, `findAltFunc`, `pinSupportsFunction`).
  - `board.hpp`: `Board`, `PinOverlay`, `ExternalFlash`, `LinkPin`, overlay helpers (`pinFlags`, `pinGroup`, `pinLabel`, `isModulePinAllowed`, `isLinkPinAllowed`), and the host link helpers `offersUartLink()` and `offersTransport()`.
  - `checker.hpp`: the incremental `LayoutChecker` (multi_controller/D-88), `checkLayout()`, which runs one over a whole layout, and the bounded stack-only `checkInstance()` and `isValidUartLink()`.
  - `claims.hpp`: `claimsFor()`, which turns a type's pin needs and its param values into `PinClaimRequest`s.
  - `drive.hpp`: `resolveDrive()`, `findDriveLevel()` and `driveLimit()` ([drive levels](#drive-levels)).
  - `pin_set.hpp`: `PinSet`, a fixed 256-bit set of pin codes.
  - `registry.hpp`: generated registry enums, MCU and board table exports.

## Pin encoding (`uint8_t`)

- **STM32**: `(port - 'A') << 4 | pin` (`PA0 = 0x00`, `PK15 = 0xAF`; `stm32Pin('A', 8)`).
- **ESP32-S3**: GPIO number (`0..48`, excluding `22..25`).
- **`kNoPin = 0xFF`**: optional or unset pin (skipped by checker).

## Drive levels

An output pin's drive is a level: `low`, `medium`, `high`, `very_high`, or
`auto` (`DriveLevel`, pin_drive/D-1). An MCU's `drive` table holds, per level it
has, the value its GPIO driver takes (`register_value`), whether the chip's I/O
compensation cell must be on (`compensation`), and what the datasheet gives: a
maximum clock with its load on STM32, a current on the ESP32-S3 (0: not given).
It also holds the default levels and the pins that differ, such as the STM32
backup-domain pins PC13 to PC15, limited to `low`.

`resolveDrive(mcu, pin, fn, setting, spi_hz)` turns a setting into one of those
entries, the same way for the firmware, the aux link and the host:

- **A fixed level** gives its entry, or `nullptr` when the chip or the pin lacks
  it. It is never rounded (pin_drive/D-16).
- **`auto`** (pin_drive/D-9) gives the pin's default. On STM32 that is `medium`,
  or `low` for `GpioOpenDrain` (reset lines; the I2C pins stay at `medium`); on
  the ESP32-S3 it is the pin's reset level.
- **`auto` on an SPI pin** of a chip with ratings rises to the lowest level rated
  for at least twice `spi_hz`, or to the highest one. A pin's limit
  (`driveLimit()`) caps it.
- **`spi_hz`** is the clock the SPI driver reports, not the requested one
  (pin_drive/D-21); 0 means it isn't known yet and gives the default.
- A pin the MCU lacks, and an `Mcu` without a drive table (a hand-built one, as in
  `bus.sim`), give `nullptr`.

## Checker rules

### Pin groups

A board pin may belong to a group (`group:` in its board YAML,
`PinOverlay::group`) instead of being reserved: on the S3 devkit `octal` is
GPIO33–37 (octal PSRAM's extra data and strobe pins) and `psram` is GPIO26
(PSRAM's chip select).

- A pin of a closed group is treated as `kReserved`
  (`pinFlags(board, pin, closed_groups)`, `CheckOptions::closed_groups`).
- Every default is `pin_group::kAll`, all closed, so a caller that can't know the
  device's PSRAM (offline host planning, the aux boards) refuses those pins.
- The firmware core opens them from the PSRAM that came up at boot and reports
  the closed set in GET_INFO (bit 0 octal, bit 1 psram), which online host
  planning applies.
- An open group permits manual pin assignments that pass the usual checks. Host
  auto-allocation prefers ungrouped pins and uses open groups as a last resort.

### Pins

The checker checks:

- pin existence;
- `kReserved` / `extra_reserved_pins` (a `PinSet`) / `kLinkOnly` (blocked for
  modules, allowed when `check_link_pins` is true);
- `kInputOnly` on outputs and `kUnsafeAtReset` on outputs;
- pin uniqueness within and across valid instances.

Failed instances in `checkLayout()` do not reserve pins or units against later
instances.

### Peripherals

- **Pooled MCUs (`gpio_matrix == true`, ESP32-S3):** validates unit bounds
  against `PeripheralPool`, tracks exclusive units, per-unit SPI chip-select
  limits (`unit_cs_limits`, `CsLimit` for `PinFunction::SpiCs`), and pool
  capacity, and enforces shared `sub_unit` frequencies (e.g. LEDC timers sharing
  a frequency across channels).
- **Fixed-AF MCUs (`gpio_matrix == false`, STM32):** resolves
  `(peripheral, unit, channel, alt_func)` from `PinDesc::alt_funcs`, and
  enforces:
  - group coherence (e.g. encoder A/B on distinct CH1/CH2 of one encoder-capable
    timer, I2C SDA/SCL on one I2C peripheral; `PinFunction::SpiCs` uses any
    output GPIO in the SPI group);
  - exclusive ownership for encoders/buses;
  - shared `Timer` PWM channels at a single frequency (`FrequencyConflict` on
    mismatch, `ChannelConflict` on duplicate channel).
- **Units (multi_controller/D-87):**
  - With `require_explicit_units`, a peripheral claim without its unit, or an
    LEDC claim without its timer (`sub_unit`), is `UnitRequired`; without it the
    checker picks free units (`PoolExhausted` when none is left).
  - A sub-unit is `InvalidUnit` on a peripheral without frequency units (MCPWM,
    PCNT, every STM32 peripheral).
  - A layout that would hold more than `kMaxUnitClaims` units or
    `kMaxFreqClaims` frequency units is `TooManyClaims`, as is an instance with
    more than `kMaxPinsPerInstance` pins.

### API

- **`LayoutChecker` (multi_controller/D-88):** `reset(board, opts)`, then
  `check(instance)` per instance and `commit()` for the ones the caller keeps; a
  check that is not committed reserves nothing. It holds about 2.3 KB (the
  committed state and one instance's delta), so the device keeps one in
  setup-time storage instead of on a task stack. `checkLayout()` takes the caller's
  one, since no function of a microcontroller build may have a frame over 1 KB.
- **Claims from needs:** `claimsFor(needs, frequency_param_id, value, out)` takes
  any needs table shaped like `protocol::defs::PinNeed` (multi_controller/D-96):
  the pin, unit and sub-unit come from the named params (`kNoParamId` for none),
  and the frequency param sets `frequency_hz` on PWM claims.

## Generators

```bash
python tools/hwcaps/gen.py            # regenerate registry, MCU and board tables and docs/boards/
python tools/hwcaps/gen.py --check    # verify generated files are current (runs in `gen`)
```

It shares its write-or-check loop (stale and orphan files) and its
duplicate-key YAML loader with the protocol generator, in
[`tools/genlib/`](../tools/genlib/README.md).

A module type's pin needs (the function of each `gpio` param, its group,
its unit and sub-unit params, its drive setting and its frequency param) live in the type
descriptor, `protocol::defs::TypeDesc::pin_needs`, generated from
`protocol/defs/` by `tools/gen/gen.py` (multi_controller/D-96). hwcaps has no protocol
dependency: callers turn needs into `PinClaimRequest`s.
`protocol::defs::PinFunction` mirrors `PinFunction` here, checked by
`protocol/test/test_pin_needs.cpp`.

## Consumers and packaging

- Firmware core: `CoreConfig::board` (the S3 devkit or the WeAct H723)
  decides which pins a layout and the serial link may use: layout validation runs
  one `LayoutChecker` over every instance, buses included, and the link settings
  use `isValidUartLink()`. IDF builds it as the `hwcaps` component
  (`EXTRA_COMPONENT_DIRS`); native builds add it through
  `firmware/components/native.cmake` unless the caller already did.
- `libdrivelink` links it PUBLIC (`find_dependency(drivelink_hwcaps)` in its
  package config); the host superbuild adds it beside `protocol/`.
- `aux_controller/test/native` builds it with `-pedantic-errors` too and
  checks the aux devkit board files against the generated aux boards.
- ROS: the `drivelink_hwcaps` package ([package.xml](package.xml)), built
  before `drivelink` by `tools/ros_check.sh` and `tools/package_ros.py`.
- The STM32 tables derive from STM32_open_pin_data (BSD-3-Clause), listed in
  the third-party notices of the firmware, the F411 aux, the host and the GUI.
