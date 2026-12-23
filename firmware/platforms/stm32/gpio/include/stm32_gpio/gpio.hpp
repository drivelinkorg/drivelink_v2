#pragma once

#include <cstdint>

/// STM32 GPIO pin setup and writes, on the register layout every STM32 since
/// the F2 shares (MODER, OTYPER, OSPEEDR, PUPDR, IDR, BSRR, AFR). The port clock
/// is family-specific: RCC AHB4ENR on the H7, AHB1ENR on the F4
/// (`src/family/<family>/gpio_family.hpp`).
///
/// Pins use the `hwcaps` STM32 code: port index (A = 0 .. K = 10) in the high
/// nibble, pin number in the low nibble.
///
/// Configuration changes are read-modify-writes of registers shared by the
/// port's 16 pins, so each one runs with interrupts masked (PRIMASK, a few
/// dozen cycles) and may be called from any task. All but `setSpeed()` are for
/// setup time only. `write()` uses BSRR and `read()` reads IDR; both are safe anywhere, including an ISR.
namespace stm32_gpio {

struct Pin {
    uint8_t port = 0xFF;   ///< A = 0 .. K = 10
    uint8_t number = 0xFF; ///< 0..15
};

inline constexpr uint8_t kMaxPort = 10; // GPIOK

/// The pin a `hwcaps` STM32 code names (`stm32Pin()` inverted).
constexpr Pin fromCode(uint8_t code) noexcept
{
    return Pin{static_cast<uint8_t>(code >> 4U), static_cast<uint8_t>(code & 0x0FU)};
}

constexpr bool isValid(Pin pin) noexcept { return pin.port <= kMaxPort && pin.number <= 15U; }

enum class Pull : uint8_t { None = 0, Up = 1, Down = 2 };

/// OSPEEDR values. Medium suits timer pins and slow buses; SPI above a few
/// MHz wants High so its edges stay sharp.
enum class Speed : uint8_t { Low = 0, Medium = 1, High = 2, VeryHigh = 3 };

/// OTYPER: push-pull, or open-drain for I2C and wired-OR lines.
enum class Drive : uint8_t { PushPull = 0, OpenDrain = 1 };

/// Enable the port's clock. Idempotent.
void enablePort(Pin pin) noexcept;

/// Hand the pin to a peripheral: alternate function `af`, with `pull`,
/// `drive` and `speed` (push-pull, medium by default). I2C pins take
/// `Drive::OpenDrain`. The pin is switched to AF mode last, so the
/// peripheral's output must already be at its idle level.
void setAlternate(Pin pin, uint8_t af, Pull pull, Drive drive = Drive::PushPull,
                  Speed speed = Speed::Medium) noexcept;

/// Push-pull output, driven to `level` before the mode changes, so it never
/// shows the other level.
void setOutput(Pin pin, bool level, Speed speed = Speed::Medium) noexcept;

/// Open-drain output with `pull`. `level` true releases the line and false
/// pulls it low. The level is written before the mode changes, so a line
/// set up released is never pulled low on the way.
void setOpenDrain(Pin pin, bool level, Pull pull = Pull::None) noexcept;

/// Change only the speed of a pin that is set up already, in any mode. The pin keeps
/// driving; an edge at that moment has either speed. Not limited to setup time.
/// The caller checks the pin: one more isValid() call here makes GCC put it out of line,
/// which costs the F411 bootloaders 44 bytes for a call they never make.
void setSpeed(Pin pin, Speed speed) noexcept;

/// Back to the reset state of an STM32 pin: analog, no pull (high-Z).
void setAnalog(Pin pin) noexcept;

/// Drive an output pin through BSRR. On an open-drain pin, true releases it.
void write(Pin pin, bool level) noexcept;

/// The level the pin's input stage sees (IDR), in any mode but analog. An
/// open-drain line reads low while anyone pulls it low. False for an
/// invalid pin.
bool read(Pin pin) noexcept;

} // namespace stm32_gpio
