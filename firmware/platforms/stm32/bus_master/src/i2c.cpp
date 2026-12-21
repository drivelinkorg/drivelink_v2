// bus_master::I2cMaster on the STM32 I2C v2 driver (stm32_i2c).

#include "bus_master/i2c.hpp"

#include <array>
#include <new>

#include "core_os/clock.hpp"
#include "errors.hpp"
#include "stm32_gpio/gpio.hpp"
#include "stm32_i2c/master.hpp"
#include "stm32_i2c/timing.hpp"
#include "stm32_module_adapters/adapters.hpp"

namespace bus_master {
namespace {

namespace hc = drivelink::hwcaps;

/// One driver per I2C unit number (I2C1..I2C5); the driver claims the unit.
std::array<stm32_i2c::Master, 6> g_units;

struct DeviceRecord {
    uint8_t address = 0;
    uint32_t timingr = 0;
};

stm32_gpio::Pin gpioOf(uint8_t pin) { return stm32_gpio::fromCode(pin); }

struct AlternatePins {
    uint8_t sda;
    uint8_t scl;
    uint8_t sda_af;
    uint8_t scl_af;

    static void configure(void *context) noexcept
    {
        const auto &pins = *static_cast<const AlternatePins *>(context);
        // Configure open-drain AF before PE is set. The bench adds 2 kΩ
        // pull-ups to 3V3 alongside the weak internal pull-ups (multi_controller/D-166).
        using stm32_gpio::Drive;
        using stm32_gpio::Pull;
        stm32_gpio::setAlternate(gpioOf(pins.sda), pins.sda_af, Pull::Up, Drive::OpenDrain);
        stm32_gpio::setAlternate(gpioOf(pins.scl), pins.scl_af, Pull::Up, Drive::OpenDrain);
    }
};

struct GpioLines {
    stm32_gpio::Pin sda;
    stm32_gpio::Pin scl;

    void setSda(bool released) const { stm32_gpio::write(sda, released); }
    void setScl(bool released) const { stm32_gpio::write(scl, released); }
    bool sdaHigh() const { return stm32_gpio::read(sda); }
    bool sclHigh() const { return stm32_gpio::read(scl); }
    void delayUs(uint32_t us) const
    {
        const int64_t until = core_os::nowUs() + us;
        while (core_os::nowUs() < until) {}
    }
};

} // namespace

// An estimate from the driver's code path, not a measurement: transfer()
// reads the clock, then about 30 register accesses on the 120 MHz APB and a
// notification clear (about 1 µs) before CR2.START; the START condition
// follows within one SCL period (2.5 µs at 400 kHz). The bench can measure
// it against the aux's timestamps (M11 Session B).
constinit const int64_t kI2cCallToRequestUs = 5;

I2cFailure i2cFailure(core_os::Err err)
{
    if (err == stm32_i2c::kErrIo) {
        return I2cFailure::Aborted; // NACK or arbitration loss
    }
    return err == stm32_i2c::kErrTimeout ? I2cFailure::Timeout : I2cFailure::Driver;
}

I2cMaster::~I2cMaster()
{
    (void)close();
    if (m_sda != m_scl) {
        // Released and high-Z: nothing holds the lines after the owner goes.
        stm32_gpio::setAnalog(gpioOf(m_sda));
        stm32_gpio::setAnalog(gpioOf(m_scl));
    }
}

core_os::Err I2cMaster::open(uint8_t unit, uint8_t sda, uint8_t scl)
{
    if (m_handle != nullptr || unit >= g_units.size()) {
        return m_handle != nullptr ? stm32_bus::kErrBusy : stm32_bus::kErrInvalidArg;
    }
    uint8_t sda_af = 0;
    uint8_t scl_af = 0;
    if (sda == scl ||
        !stm32_module_adapters::findAltFunction(sda, hc::PinFunction::I2cSda, hc::PeripheralKind::I2c, unit, sda_af) ||
        !stm32_module_adapters::findAltFunction(scl, hc::PinFunction::I2cScl, hc::PeripheralKind::I2c, unit, scl_af)) {
        return stm32_bus::kErrInvalidArg;
    }
    stm32_i2c::Master &master = g_units[unit];
    AlternatePins pins{sda, scl, sda_af, scl_af};
    const int32_t err = master.open(unit, AlternatePins::configure, &pins);
    if (err != stm32_i2c::kOk) {
        return err;
    }
    m_handle = &master;
    m_sda = sda;
    m_scl = scl;
    m_gpio_clear_mode = false;
    return core_os::kOk;
}

core_os::Err I2cMaster::close()
{
    if (m_handle == nullptr) {
        return core_os::kOk;
    }
    static_cast<stm32_i2c::Master *>(m_handle)->close();
    m_handle = nullptr;
    return core_os::kOk;
}

core_os::Err I2cMaster::add(Device &device, uint8_t address, uint32_t hz)
{
    if (m_handle == nullptr || device.ready() || address > 0x7FU) {
        return stm32_bus::kErrInvalidArg;
    }
    const auto &master = *static_cast<const stm32_i2c::Master *>(m_handle);
    const stm32_i2c::UnitInfo *info = stm32_i2c::findUnit(master.unit());
    const stm32_i2c::Timing timing = info ? stm32_i2c::i2cTiming(stm32_i2c::clockHz(*info), hz) : stm32_i2c::Timing{};
    if (!timing.valid) {
        return stm32_bus::kErrInvalidArg;
    }
    auto *record = new (std::nothrow) DeviceRecord{address, timing.timingr};
    if (record == nullptr) {
        return stm32_bus::kErrNoMem;
    }
    device.m_handle = record;
    return core_os::kOk;
}

core_os::Err I2cMaster::remove(Device &device)
{
    delete static_cast<DeviceRecord *>(device.m_handle);
    device.m_handle = nullptr;
    return core_os::kOk;
}

core_os::Err I2cMaster::transfer(const Device &device, std::span<const uint8_t> tx, std::span<uint8_t> rx,
                                uint16_t timeout_ms, int64_t *called_at_us, I2cDriverCounts *counts)
{
    if (counts != nullptr) {
        *counts = {};
    }
    if (called_at_us) {
        *called_at_us = core_os::nowUs();
    }
    if (m_handle == nullptr || !device.ready()) {
        return stm32_bus::kErrInvalidArg;
    }
    const auto &record = *static_cast<const DeviceRecord *>(device.m_handle);
    auto &master = *static_cast<stm32_i2c::Master *>(m_handle);
    const uint32_t bus_errors = counts != nullptr ? master.busErrors() : 0U;
    const uint32_t unit_resets = counts != nullptr ? master.unitResets() : 0U;
    // The driver's wait rounds up to whole ticks and adds one.
    const auto err = master.transfer(record.address, record.timingr, tx, rx, timeout_ms);
    if (counts != nullptr) {
        *counts = {master.busErrors() - bus_errors, master.unitResets() - unit_resets};
    }
    return err;
}

uint8_t I2cMaster::lowLines() const
{
    if (m_sda == m_scl) {
        return 0;
    }
    // IDR reads the pad in alternate-function and GPIO modes alike.
    const bool sda = !stm32_gpio::read(gpioOf(m_sda));
    const bool scl = !stm32_gpio::read(gpioOf(m_scl));
    return static_cast<uint8_t>((sda ? kSdaLow : 0U) | (scl ? kSclLow : 0U));
}

I2cClearResult I2cMaster::clearLines()
{
    if (m_handle != nullptr || m_sda == m_scl) {
        return {stm32_bus::kErrBusy, lowLines()};
    }
    // Open-drain GPIO, latches loaded released before the mode changes.
    GpioLines pins{gpioOf(m_sda), gpioOf(m_scl)};
    stm32_gpio::setOpenDrain(pins.sda, true, stm32_gpio::Pull::Up);
    stm32_gpio::setOpenDrain(pins.scl, true, stm32_gpio::Pull::Up);
    m_gpio_clear_mode = true;
    const bool clear = clockI2cClear(pins);
    return {clear ? core_os::kOk : stm32_i2c::kErrTimeout, lowLines()};
}

} // namespace bus_master
