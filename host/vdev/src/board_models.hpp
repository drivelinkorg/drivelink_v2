#pragma once

// The board that vdev's hardware models follow (README.md, "Models by board"): one call sets
// it for all of them. Each model takes from it which rules apply and which error codes its driver
// reports, so a refusal on vdev carries the number that the board would send.
#include <array>
#include <cstdint>

#include "core/module_type.hpp"
#include "core_os/types.hpp"
#include "drivelink/hwcaps/board.hpp"
#include "module_catalog/module_types.hpp"

namespace vdev::models {

/// Whose drivers a model stands for.
enum class Family : uint8_t {
    Esp32s3,   ///< ESP-IDF v5.5.2 below firmware/platforms/esp_idf
    Stm32h723, ///< firmware/platforms/stm32
};

/// The driver errors of a family, by meaning.
struct DriverErrors {
    core_os::Err invalid_arg;      ///< no such unit, a bad pin, or a value the hardware can't take
    core_os::Err taken;            ///< the unit, or its frequency, belongs to another owner
    core_os::Err no_memory;        ///< no driver record or buffer left
    core_os::Err port_unavailable; ///< bus_master::unavailablePortError()
    core_os::Err i2c_nack;         ///< an I2C transfer that wasn't acknowledged
    core_os::Err i2c_timeout;      ///< the driver's own timeout code
    core_os::Err i2c_held;         ///< an I2C transfer on lines that something holds low
};

/// Sets the board of every model, before the core boots. The models keep a reference.
void setBoard(const drivelink::hwcaps::Board &board);
const drivelink::hwcaps::Board &board();
Family family();
const DriverErrors &errors();

/// True when `board()` has the pin and it can be an output.
bool outputPin(uint8_t pin);
/// True when `board()` has the pin.
bool inputPin(uint8_t pin);

/// True when `board()` has that unit of `peripheral`: in the MCU's pool on the S3, whose matrix takes any pin, and
/// on the H723 on a pin that serves `fn` there.
bool hasUnit(drivelink::hwcaps::PeripheralKind peripheral, drivelink::hwcaps::PinFunction fn, uint8_t unit);

/// vdev's module types: the list of the main-controller targets, then `bus.sim`.
using ModuleTypes = std::array<const core::ModuleType *, module_catalog::kModuleTypes.size() + 1U>;
const ModuleTypes &moduleTypes();

} // namespace vdev::models
