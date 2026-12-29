#include "board_models.hpp"

#include <algorithm>
#include <atomic>

#include "bus_sim.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "stm32_module_adapters/adapters.hpp"

namespace vdev::models {
namespace {
namespace hw = drivelink::hwcaps;

std::atomic<const hw::Board *> g_board{&hw::kBoardEsp32s3Devkit};

// esp_err.h, as the ESP-IDF drivers return them. i2c_master.c (v5.5.2) ends a synchronous transfer
// with ESP_ERR_INVALID_STATE whenever it isn't done: on a NACK and on held lines alike. It
// returns ESP_ERR_TIMEOUT only while it waits for the bus lock.
constexpr DriverErrors kEsp32s3{
    .invalid_arg = 0x102,      // ESP_ERR_INVALID_ARG
    .taken = 0x103,            // ESP_ERR_INVALID_STATE
    .no_memory = 0x101,        // ESP_ERR_NO_MEM
    .port_unavailable = 0x105, // ESP_ERR_NOT_FOUND (bus_master_idf/src/gpio.cpp)
    .i2c_nack = 0x103,         // ESP_ERR_INVALID_STATE
    .i2c_timeout = 0x107,      // ESP_ERR_TIMEOUT
    .i2c_held = 0x103,         // ESP_ERR_INVALID_STATE
};

// Negative errno: stm32/bus_master/src/errors.hpp, stm32_tim/timer.hpp, stm32_i2c/master.hpp.
constexpr DriverErrors kStm32h723{
    .invalid_arg = -22,
    .taken = -16,
    .no_memory = -12,
    .port_unavailable = -16, // stm32/bus_master/src/gpio.cpp
    .i2c_nack = -5,
    .i2c_timeout = -110,
    .i2c_held = -110, // assumed: H723-I2C-FAIL in model_rules.hpp
};

} // namespace

void setBoard(const hw::Board &board)
{
    g_board.store(&board);
    stm32_module_adapters::setMcu(*board.mcu); // the firmware's own pin lookup reads this table
}

const hw::Board &board() { return *g_board.load(); }

Family family() { return board().mcu->kind == hw::McuKind::Stm32h723 ? Family::Stm32h723 : Family::Esp32s3; }

const DriverErrors &errors() { return family() == Family::Stm32h723 ? kStm32h723 : kEsp32s3; }

bool inputPin(uint8_t pin) { return hw::findPin(*board().mcu, pin) != nullptr; }

bool outputPin(uint8_t pin)
{
    const hw::PinDesc *desc = hw::findPin(*board().mcu, pin);
    return desc != nullptr && (desc->flags & hw::pin_flag::kInputOnly) == 0U;
}

bool hasUnit(hw::PeripheralKind peripheral, hw::PinFunction fn, uint8_t unit)
{
    const hw::Mcu &mcu = *board().mcu;
    if (mcu.gpio_matrix) {
        const hw::PeripheralPool *pool = hw::findPool(mcu, peripheral);
        return pool != nullptr && unit >= pool->first_unit && unit < pool->first_unit + pool->unit_count;
    }
    return std::ranges::any_of(mcu.pins, [&](const hw::PinDesc &pin) {
        return hw::findAltFunc(pin, fn, unit, peripheral) != nullptr;
    });
}

const ModuleTypes &moduleTypes()
{
    static const ModuleTypes types = [] {
        ModuleTypes all{};
        std::ranges::copy(module_catalog::kModuleTypes, all.begin());
        all.back() = &mod_bus::sim::kBusSimType;
        return all;
    }();
    return types;
}

} // namespace vdev::models
