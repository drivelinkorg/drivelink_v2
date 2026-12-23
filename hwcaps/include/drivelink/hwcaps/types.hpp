#pragma once

/// Pure C++20 hardware capability primitive types (pins, functions, peripherals).

#include <cstdint>
#include <span>

namespace drivelink::hwcaps {

inline constexpr uint8_t kNoPin = 0xFFU;
inline constexpr uint8_t kNoUnit = 0xFFU;
inline constexpr uint8_t kNoChannel = 0xFFU;
inline constexpr uint8_t kNoAltFunc = 0xFFU;
inline constexpr uint8_t kNoGroup = 0U;

/// Encode an STM32 pin `(port_index 'A'..'K' -> 0..10, pin 0..15)` into a u8 code.
constexpr uint8_t stm32Pin(char port, uint8_t pin) noexcept
{
    return static_cast<uint8_t>((static_cast<uint8_t>(port - 'A') << 4U) | (pin & 0x0FU));
}

namespace pin_flag {
inline constexpr uint8_t kNone = 0U;
inline constexpr uint8_t kReserved = 0x01U;      ///< never usable (flash, PSRAM, USB, crystals, SWD)
inline constexpr uint8_t kBoardUsed = 0x02U;     ///< wired on board (LED, key, optional socket)
inline constexpr uint8_t kStrap = 0x04U;         ///< boot-strapping pin
inline constexpr uint8_t kUnsafeAtReset = 0x08U; ///< pulled/driven at reset: refused for outputs
inline constexpr uint8_t kInputOnly = 0x10U;     ///< hardware input-only pin: refused for outputs
inline constexpr uint8_t kLinkOnly = 0x20U;      ///< allowed for UART host link only, never modules
} // namespace pin_flag

/// Board pin groups: pins a board gives up only while the hardware behind them is
/// in use. A pin in a closed group is refused like `kReserved`. The device closes a
/// group at boot from what it found (the ESP32-S3 closes `kOctal` when octal PSRAM
/// came up, `kPsram` when any PSRAM did); a caller that doesn't know the device's
/// state treats every group as closed (`kAll`, the default everywhere). A pin is in
/// at most one group. The bits are the ones GET_INFO reports.
namespace pin_group {
inline constexpr uint8_t kNone = 0U;
inline constexpr uint8_t kOctal = 0x01U; ///< octal PSRAM's extra data and strobe pins
inline constexpr uint8_t kPsram = 0x02U; ///< any PSRAM's chip select
inline constexpr uint8_t kAll = kOctal | kPsram;
} // namespace pin_group

/// Logical role requested for a pin by a module type or link.
enum class PinFunction : uint8_t {
    None = 0,
    GpioIn = 1,
    GpioOut = 2,
    GpioOpenDrain = 3,
    MotorPwm = 4,
    ServoPwm = 5,
    EncoderA = 6,
    EncoderB = 7,
    I2cSda = 8,
    I2cScl = 9,
    SpiSclk = 10,
    SpiMosi = 11,
    SpiMiso = 12,
    SpiNss = 13,
    UartTx = 14,
    UartRx = 15,
    SpiCs = 16,
};

constexpr bool isOutputFunction(PinFunction fn) noexcept
{
    switch (fn) {
        case PinFunction::GpioOut:
        case PinFunction::GpioOpenDrain:
        case PinFunction::MotorPwm:
        case PinFunction::ServoPwm:
        case PinFunction::I2cSda:
        case PinFunction::I2cScl:
        case PinFunction::SpiSclk:
        case PinFunction::SpiMosi:
        case PinFunction::SpiNss:
        case PinFunction::SpiCs:
        case PinFunction::UartTx:
            return true;
        case PinFunction::None:
        case PinFunction::GpioIn:
        case PinFunction::EncoderA:
        case PinFunction::EncoderB:
        case PinFunction::SpiMiso:
        case PinFunction::UartRx:
            return false;
    }
    return false;
}

constexpr bool isPeripheralFunction(PinFunction fn) noexcept
{
    switch (fn) {
        case PinFunction::None:
        case PinFunction::GpioIn:
        case PinFunction::GpioOut:
        case PinFunction::GpioOpenDrain:
            return false;
        case PinFunction::MotorPwm:
        case PinFunction::ServoPwm:
        case PinFunction::EncoderA:
        case PinFunction::EncoderB:
        case PinFunction::I2cSda:
        case PinFunction::I2cScl:
        case PinFunction::SpiSclk:
        case PinFunction::SpiMosi:
        case PinFunction::SpiMiso:
        case PinFunction::SpiNss:
        case PinFunction::SpiCs:
        case PinFunction::UartTx:
        case PinFunction::UartRx:
            return true;
    }
    return false;
}

/// Hardware peripheral block kind.
enum class PeripheralKind : uint8_t {
    None = 0,
    Gpio = 1,
    Timer = 2,
    Mcpwm = 3,
    Pcnt = 4,
    Ledc = 5,
    I2c = 6,
    Spi = 7,
    Uart = 8,
    PwmSlice = 9, ///< reserved for RP2350
    Pio = 10,     ///< reserved for RP2350
    Hrtim = 11,   ///< reserved for STM32G474
    Octospi = 12, ///< STM32 OCTOSPI (external flash only)
};

/// One fixed alternate-function mapping on a non-GPIO-matrix MCU.
struct PinAltFunc {
    PinFunction fn = PinFunction::None;
    PeripheralKind peripheral = PeripheralKind::None;
    uint8_t unit = kNoUnit;
    uint8_t channel = kNoChannel;
    uint8_t alt_func = kNoAltFunc;
};

/// One physical I/O pin on an MCU.
struct PinDesc {
    uint8_t code = kNoPin;
    const char *name = "";
    uint8_t flags = pin_flag::kNone;
    std::span<const PinAltFunc> alt_funcs{};
};

/// A pooled peripheral on a GPIO-matrix MCU (e.g. ESP32-S3 MCPWM, LEDC, PCNT).
struct PeripheralPool {
    PeripheralKind peripheral = PeripheralKind::None;
    uint8_t first_unit = 0;
    uint8_t unit_count = 0;
    uint8_t freq_first_unit = 0;
    uint8_t freq_unit_count = 0; ///< 0: each unit owns its frequency; >0: shared frequency units (LEDC timers)
    bool exclusive = true;
    /// Optional per-unit chip-select limits, indexed by `unit - first_unit` (0 = unlimited).
    std::span<const uint8_t> unit_cs_limits{};
};

/// How hard and how fast a chip switches an output pin (pin_drive/D-1). The numbers are wire
/// values, mirrored from `tools/genlib/drive_levels.py`. A name is a step of its own
/// chip: the same one isn't the same strength on two chips.
enum class DriveLevel : uint8_t {
    Auto = 0, ///< `resolveDrive()` (drive.hpp) picks the level
    Low = 1,
    Medium = 2,
    High = 3,
    VeryHigh = 4,
};

/// One fixed level of an MCU.
struct DriveLevelDesc {
    DriveLevel level = DriveLevel::Auto; ///< never `Auto` in a table
    uint8_t register_value = 0;          ///< as the chip's GPIO driver takes it: STM32 OSPEEDR, IDF `gpio_drive_cap_t`
    uint8_t rated_mhz = 0;               ///< the datasheet's maximum clock at `load_pf`; 0 where the vendor gives none
    uint8_t load_pf = 0;
    uint8_t current_ma = 0;    ///< the vendor's approximate drive current; 0 where it gives none
    bool compensation = false; ///< its rating needs the chip's I/O compensation cell
};

/// A pin whose default level or highest level differs from the chip's.
struct DrivePin {
    uint8_t code = kNoPin;
    DriveLevel default_level = DriveLevel::Auto;
    DriveLevel max_level = DriveLevel::Auto;
};

/// An MCU's output drive levels. A default level is the one a pin runs at when nothing sets it.
struct DriveTable {
    std::span<const DriveLevelDesc> levels{}; ///< ascending; a level that isn't listed is one the chip lacks
    DriveLevel default_level = DriveLevel::Auto;
    /// The default of a `PinFunction::GpioOpenDrain` pin (a reset line, not I2C); `Auto`: as any other pin.
    DriveLevel open_drain_level = DriveLevel::Auto;
    std::span<const DrivePin> pins{};
};

} // namespace drivelink::hwcaps
