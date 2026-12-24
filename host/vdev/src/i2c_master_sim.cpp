// vdev's implementation of the bus_master symbols bus.i2c links
// (imu_i2c/D-39): an I2C master whose units each reach their own i2c_sim bus with the
// four simulated sensors, the pin checks for vdev's board, and real sleeps.
// The error codes are the ESP32-S3 backend's, as vdev reports that board's
// numbers elsewhere.
#include "i2c_master_sim.hpp"

#include <array>
#include <chrono>
#include <mutex>
#include <thread>

#include "bus_master/gpio.hpp"
#include "bus_master/i2c.hpp"
#include "core_os/clock.hpp"
#include "drivelink/hwcaps/board.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "drivelink/protocol/defs.hpp"
#include "i2c_sim/bno055.hpp"
#include "i2c_sim/bus.hpp"
#include "i2c_sim/motion.hpp"
#include "i2c_sim/mpu6050.hpp"

namespace {
namespace hw = drivelink::hwcaps;

// ESP-IDF's codes (esp_err.h), as the S3 backend reports them.
constexpr core_os::Err kFail = -1;              // ESP_FAIL
constexpr core_os::Err kInvalidArg = 0x102;     // ESP_ERR_INVALID_ARG
constexpr core_os::Err kNotFound = 0x105;       // ESP_ERR_NOT_FOUND
constexpr core_os::Err kTimeout = 0x107;        // ESP_ERR_TIMEOUT
constexpr core_os::Err kInvalidResponse = 0x108; // ESP_ERR_INVALID_RESPONSE: a NACK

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
};

constexpr size_t kUnits = 8;

struct Sensors {
    std::mutex mutex;
    i2c_sim::Motion motion;
    std::array<Unit, kUnits> units;
    const hw::Board *board = &hw::kBoardEsp32s3Devkit;

    Sensors()
    {
        for (auto &unit : units) {
            for (size_t i = 0; i < 2; ++i) {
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

Unit *unitOf(unsigned unit) { return unit < kUnits ? &sensors().units[unit] : nullptr; }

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

void setBoard(const hw::Board &board)
{
    std::lock_guard lock(sensors().mutex);
    sensors().board = &board;
}

bool setMotionRate(float rad_s)
{
    std::lock_guard lock(sensors().mutex);
    sensors().motion.setRate(rad_s, sensorClock());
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

bool validInputPin(uint8_t pin)
{
    std::lock_guard lock(sensors().mutex);
    return hw::findPin(*sensors().board->mcu, pin) != nullptr;
}

bool validOutputPin(uint8_t pin)
{
    std::lock_guard lock(sensors().mutex);
    const auto *desc = hw::findPin(*sensors().board->mcu, pin);
    return desc != nullptr && (desc->flags & hw::pin_flag::kInputOnly) == 0U;
}

core_os::Err invalidPinError() { return kInvalidArg; }
core_os::Err unavailablePortError() { return kNotFound; }

void sleepMs(uint32_t ms)
{
    // A minimum, as the sensors enforce their wait times: on Windows one sleep
    // can return a little early.
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < until) { std::this_thread::sleep_until(until); }
}

// The S3 backend's figure; vdev has no wire.
const int64_t kI2cCallToRequestUs = 33;

Boot0::~Boot0() { reset(); }

core_os::Err Boot0::open(uint8_t pin)
{
    if (pin == drivelink::protocol::defs::kNoGpio) { return core_os::kOk; }
    if (!validOutputPin(pin)) { return kInvalidArg; }
    m_pin = pin; // simulated: nothing to drive
    return core_os::kOk;
}

core_os::Err Boot0::set(bool) { return core_os::kOk; }

void Boot0::reset() { m_pin = -1; }

I2cFailure i2cFailure(core_os::Err err)
{
    if (err == kInvalidResponse) { return I2cFailure::Aborted; }
    return err == kTimeout ? I2cFailure::Timeout : I2cFailure::Driver;
}

I2cMaster::~I2cMaster() { (void)close(); }

core_os::Err I2cMaster::open(uint8_t unit, uint8_t sda, uint8_t scl)
{
    if (!validOutputPin(sda) || !validOutputPin(scl)) { return kInvalidArg; }
    Unit *u = unitOf(unit);
    if (u == nullptr) { return kNotFound; }
    if (m_handle != nullptr) { return kFail; }
    std::lock_guard lock(sensors().mutex);
    u->sda = sda;
    u->scl = scl;
    m_handle = u;
    m_sda = sda;
    m_scl = scl;
    return core_os::kOk;
}

core_os::Err I2cMaster::close()
{
    m_handle = nullptr;
    return core_os::kOk;
}

core_os::Err I2cMaster::add(Device &device, uint8_t address, uint32_t)
{
    if (m_handle == nullptr || address >= addresses.size()) { return kInvalidArg; }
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
    if (m_handle == nullptr || !device.ready()) { return kFail; }
    if (called_at_us != nullptr) { *called_at_us = core_os::nowUs(); }
    const uint8_t address = *static_cast<const uint8_t *>(device.m_handle);
    std::lock_guard lock(sensors().mutex);
    switch (static_cast<Unit *>(m_handle)->bus.transfer(address, tx, rx)) {
    case core_os::kOk: return core_os::kOk;
    case i2c_sim::kTimeout: return kTimeout;
    default: return kInvalidResponse;
    }
}

uint8_t I2cMaster::lowLines() const
{
    if (m_handle == nullptr) { return 0; }
    std::lock_guard lock(sensors().mutex);
    return static_cast<const Unit *>(m_handle)->bus.held() ? kSdaLow : 0U;
}

I2cClearResult I2cMaster::clearLines()
{
    // With the controller closed: find the unit by the pins it was open on.
    std::lock_guard lock(sensors().mutex);
    for (auto &unit : sensors().units) {
        if (unit.sda == m_sda && unit.scl == m_scl) {
            unit.bus.clearLines();
        }
    }
    return {};
}

} // namespace bus_master
