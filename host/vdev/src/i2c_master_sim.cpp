// vdev's implementation of the bus_master symbols bus.i2c links
// (imu_i2c/D-39): an I2C master whose units each reach their own i2c_sim bus with the
// four simulated sensors, the pin checks for vdev's board, and real sleeps.
// Units, refusals and error codes follow the chosen board (model_rules.hpp).
#include "i2c_master_sim.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <mutex>
#include <thread>
#include <utility>

#include "board_models.hpp"
#include "bus_master/gpio.hpp"
#include "bus_master/i2c.hpp"
#include "core_os/clock.hpp"
#include "drivelink/protocol/defs.hpp"
#include "i2c_sim/bno055.hpp"
#include "i2c_sim/bus.hpp"
#include "i2c_sim/motion.hpp"
#include "i2c_sim/mpu6050.hpp"
#include "stm32_i2c/timing.hpp"
#include "stm32_module_adapters/adapters.hpp"
#include "target_config.hpp"

namespace {
namespace hw = drivelink::hwcaps;
using vdev::models::errors;
using vdev::models::Family;
using vdev::models::family;

/// The sensors' time: monotonic for the whole process. The core's boot clock
/// restarts at REBOOT, and the sensors keep running through it.
int64_t sensorClock()
{
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
}

struct Unit {
    i2c_sim::Bus bus;
    std::array<i2c_sim::Bno055, 2> bno055;
    std::array<i2c_sim::Mpu6050, 2> mpu6050;
    uint8_t sda = drivelink::protocol::defs::kNoGpio; ///< the pins of the last open
    uint8_t scl = drivelink::protocol::defs::kNoGpio;
    bool taken = false; ///< a master has it open
};

constexpr size_t kUnits = 6; // by number: the S3's 0 and 1, the H723's 1 to 5

struct Sensors {
    std::mutex mutex;
    i2c_sim::Motion motion;
    std::array<Unit, kUnits> units;

    Sensors()
    {
        uint32_t noise_id = 0;
        for (auto &unit : units) {
            for (size_t i = 0; i < 2; ++i) {
                unit.bno055[i].noise_id = noise_id++;
                unit.mpu6050[i].noise_id = noise_id++;
                unit.bno055[i].motion = &motion;
                unit.bno055[i].useClock(sensorClock);
                unit.mpu6050[i].motion = &motion;
                unit.mpu6050[i].useClock(sensorClock);
                unit.mpu6050[i].powerOn();
                (void)unit.bus.attach(static_cast<uint8_t>(0x28 + i), unit.bno055[i]);
                (void)unit.bus.attach(static_cast<uint8_t>(0x68 + i), unit.mpu6050[i]);
            }
        }
    }
};

Sensors &sensors()
{
    static Sensors s; // powered on with the process
    return s;
}

std::array<uint8_t, 128> addresses = [] {
    std::array<uint8_t, 128> out{};
    for (size_t i = 0; i < out.size(); ++i) { out[i] = static_cast<uint8_t>(i); }
    return out;
}();

/// The unit of that number, or null when the board has none.
Unit *unitOf(unsigned unit)
{
    return unit < kUnits && vdev::models::hasUnit(hw::PeripheralKind::I2c, hw::PinFunction::I2cSda, static_cast<uint8_t>(unit))
               ? &sensors().units[unit]
               : nullptr;
}

/// The unit whose last open was on these pins, or null. Under the lock.
Unit *unitOn(uint8_t sda, uint8_t scl)
{
    const auto found = std::ranges::find_if(sensors().units, [&](const Unit &u) { return u.sda == sda && u.scl == scl; });
    return sda != scl && found != sensors().units.end() ? &*found : nullptr;
}

/// Whether the board's driver takes these pins for `unit`.
bool validPins(uint8_t unit, uint8_t sda, uint8_t scl)
{
    if (family() == Family::Esp32s3) { return vdev::models::inputPin(sda) && vdev::models::inputPin(scl); }
    std::array<stm32_module_adapters::AltPin, 2> pins{
        {{.code = sda, .fn = hw::PinFunction::I2cSda}, {.code = scl, .fn = hw::PinFunction::I2cScl}}};
    return sda != scl && stm32_module_adapters::findAltFunctions(hw::PeripheralKind::I2c, unit, pins);
}

/// Whether the driver of `unit` can make a clock of `hz`.
bool validClock(uint8_t unit, uint32_t hz)
{
    if (family() == Family::Esp32s3) { return hz > 0U; }
    const auto &clocks = target_stm32h723::kClockSummary;
    return stm32_i2c::i2cTiming(unit == 4U ? clocks.i2c4_hz : clocks.i2c1235_hz, hz).valid;
}

bool validAddress(unsigned address) { return address >= 0x08 && address <= 0x77; }

/// Runs a scenario hook on `unit`'s bus at `address`, under the lock.
template <typename Hook>
bool onBus(unsigned unit, unsigned address, Hook hook)
{
    Unit *u = unitOf(unit);
    if (u == nullptr || !validAddress(address)) { return false; }
    std::lock_guard lock(sensors().mutex);
    return hook(u->bus, static_cast<uint8_t>(address));
}
} // namespace

namespace vdev::i2c {

bool setMotionRate(float rad_s)
{
    std::lock_guard lock(sensors().mutex);
    sensors().motion.setRate(rad_s, sensorClock());
    return true;
}

bool setNoise(float scale, uint16_t seed)
{
    if (!(scale >= 0.F && scale <= i2c_sim::ImuNoise::kMaxScale)) { return false; }
    std::lock_guard lock(sensors().mutex);
    sensors().motion.noise = {.scale = scale, .seed = seed};
    return true;
}

bool fail(unsigned unit, unsigned address, bool timeout, unsigned count)
{
    return count <= i2c_sim::Bus::kMaxFailures &&
           onBus(unit, address, [&](i2c_sim::Bus &bus, uint8_t a) {
               return bus.failNext(a, count, timeout ? i2c_sim::kTimeout : i2c_sim::kNack);
           });
}

bool sensor(Sensor hook, unsigned unit, unsigned address)
{
    return onBus(unit, address, [&](i2c_sim::Bus &bus, uint8_t a) {
        switch (hook) {
        case Sensor::Unplug: return bus.unplug(a);
        case Sensor::Replug: return bus.replug(a);
        case Sensor::Reset: return bus.reset(a);
        }
        return false;
    });
}

bool hold(unsigned unit, bool on)
{
    Unit *u = unitOf(unit);
    if (u == nullptr) { return false; }
    std::lock_guard lock(sensors().mutex);
    u->bus.hold(on);
    return true;
}

} // namespace vdev::i2c

namespace bus_master {

bool validInputPin(uint8_t pin) { return vdev::models::inputPin(pin); }
bool validOutputPin(uint8_t pin) { return vdev::models::outputPin(pin); }
core_os::Err invalidPinError() { return errors().invalid_arg; }
core_os::Err unavailablePortError() { return errors().port_unavailable; }

void sleepMs(uint32_t ms)
{
    // A minimum, as the sensors enforce their wait times: on Windows one sleep
    // can return a little early.
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < until) { std::this_thread::sleep_until(until); }
}

// The S3 backend's figure, for both boards: a constant can't follow --board, and vdev has no wire.
const int64_t kI2cCallToRequestUs = 33;

Boot0::~Boot0() { reset(); }

core_os::Err Boot0::open(uint8_t pin)
{
    if (pin == drivelink::protocol::defs::kNoGpio) { return core_os::kOk; }
    if (!validOutputPin(pin)) { return errors().invalid_arg; }
    m_pin = pin; // simulated: nothing to drive
    return core_os::kOk;
}

core_os::Err Boot0::set(bool) { return core_os::kOk; }

void Boot0::reset() { m_pin = -1; }

// As bus_master_idf's and the STM32 backend's.
I2cFailure i2cFailure(core_os::Err err)
{
    constexpr core_os::Err kEspInvalidResponse = 0x108; // another way for ESP-IDF to report a NACK
    if (err == errors().i2c_nack || (family() == Family::Esp32s3 && err == kEspInvalidResponse)) {
        return I2cFailure::Aborted;
    }
    return err == errors().i2c_timeout ? I2cFailure::Timeout : I2cFailure::Driver;
}

I2cMaster::~I2cMaster() { (void)close(); }

core_os::Err I2cMaster::open(uint8_t unit, uint8_t sda, uint8_t scl)
{
    if (family() == Family::Stm32h723 && m_handle != nullptr) { return errors().taken; }
    Unit *u = unitOf(unit);
    if (u == nullptr || !validPins(unit, sda, scl)) { return errors().invalid_arg; }
    std::lock_guard lock(sensors().mutex);
    if (std::exchange(u->taken, true)) { return errors().taken; }
    u->sda = sda;
    u->scl = scl;
    m_handle = u;
    m_sda = sda;
    m_scl = scl;
    return core_os::kOk;
}

core_os::Err I2cMaster::close()
{
    if (m_handle == nullptr) { return core_os::kOk; }
    std::lock_guard lock(sensors().mutex);
    static_cast<Unit *>(m_handle)->taken = false;
    m_handle = nullptr;
    return core_os::kOk;
}

core_os::Err I2cMaster::add(Device &device, uint8_t address, uint32_t hz)
{
    if (m_handle == nullptr || address >= addresses.size()) { return errors().invalid_arg; }
    const auto unit = static_cast<uint8_t>(static_cast<const Unit *>(m_handle) - sensors().units.data());
    if (!validClock(unit, hz) || (family() == Family::Stm32h723 && device.ready())) { return errors().invalid_arg; }
    device.m_handle = &addresses[address];
    return core_os::kOk;
}

core_os::Err I2cMaster::remove(Device &device)
{
    device.m_handle = nullptr;
    return core_os::kOk;
}

core_os::Err I2cMaster::transfer(const Device &device, std::span<const uint8_t> tx, std::span<uint8_t> rx,
                                uint16_t, int64_t *called_at_us, I2cDriverCounts *counts)
{
    if (counts != nullptr) { *counts = {}; }
    if (called_at_us != nullptr) { *called_at_us = core_os::nowUs(); }
    if (m_handle == nullptr || !device.ready()) { return errors().invalid_arg; }
    const uint8_t address = *static_cast<const uint8_t *>(device.m_handle);
    std::lock_guard lock(sensors().mutex);
    i2c_sim::Bus &bus = static_cast<Unit *>(m_handle)->bus;
    const core_os::Err result = bus.transfer(address, tx, rx);
    if (result == core_os::kOk) { return core_os::kOk; }
    if (result != i2c_sim::kTimeout) { return errors().i2c_nack; }
    // The STM32 driver resets its unit after a timeout.
    if (counts != nullptr && family() == Family::Stm32h723) { counts->unit_resets = 1; }
    return bus.held() ? errors().i2c_held : errors().i2c_timeout;
}

uint8_t I2cMaster::lowLines() const
{
    std::lock_guard lock(sensors().mutex);
    const Unit *u = unitOn(m_sda, m_scl);
    return u != nullptr && u->bus.held() ? kSdaLow : 0U;
}

I2cClearResult I2cMaster::clearLines()
{
    if (family() == Family::Stm32h723 && (m_handle != nullptr || m_sda == m_scl)) {
        return {errors().taken, lowLines()};
    }
    {
        std::lock_guard lock(sensors().mutex);
        if (Unit *u = unitOn(m_sda, m_scl)) { u->bus.clearLines(); }
    }
    return {core_os::kOk, lowLines()};
}

} // namespace bus_master
