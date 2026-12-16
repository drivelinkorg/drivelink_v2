// The BNO055's register bus over the shared I2C master (D-165): platform
// neutral, so the S3 and the H723 build the same adapter. The platform
// supplies the master, its error values and the task sleep (bus_master); the
// target names the board once at startup (setBusBoard()).

#include <algorithm>
#include <array>
#include <atomic>

#include "bus_master/gpio.hpp"
#include "bus_master/i2c.hpp"
#include "drivelink/protocol/gen/type_imu_bno055.hpp"
#include "mod_bus/i2c_ports.hpp"
#include "mod_imu_bno055/bus.hpp"

namespace mod_imu_bno055 {
namespace {

namespace hw = drivelink::hwcaps;

/// The largest read (a 54-byte sample) and write (22 calibration bytes).
constexpr size_t kMaxRead = 54;
constexpr size_t kMaxWrite = 22;

std::atomic<const hw::Board *> g_board{nullptr};
std::atomic<uint8_t> g_closed_groups{hw::pin_group::kAll};

class MasterBus final : public Bus {
public:
    explicit MasterBus(const BusConfig &config) : m_config(config) {}

    core_os::Err init(uint8_t instance, uint16_t &conflict)
    {
        // The board and the groups this boot closed (core validated the
        // layout with them); refused until the target names the board.
        const hw::Board *board = g_board.load(std::memory_order_acquire);
        if (board == nullptr ||
            !validBusConfig(m_config, *board, g_closed_groups.load(std::memory_order_relaxed))) {
            return bus_master::invalidPinError();
        }
        const uint16_t owner =
            mod_bus::i2cOwner(drivelink::protocol::defs::imu_bno055::kDesc.type_id, instance);
        if (!m_claim.acquire(mod_bus::sharedI2cPorts(), m_config.unit, owner, conflict)) {
            return bus_master::unavailablePortError();
        }
        const auto err = m_master.open(m_config.unit, m_config.sda, m_config.scl);
        return err == core_os::kOk ? m_master.add(m_device, m_config.address, m_config.hz) : err;
    }

    ~MasterBus() override { (void)m_master.remove(m_device); }

    core_os::Err read(uint8_t reg, std::span<uint8_t> out) override
    {
        if (out.empty() || out.size() > kMaxRead) { return bus_master::invalidPinError(); }
        return m_master.transfer(m_device, {&reg, 1}, out, m_config.timeout_ms);
    }

    core_os::Err write(uint8_t reg, std::span<const uint8_t> bytes) override
    {
        if (bytes.empty() || bytes.size() > kMaxWrite) { return bus_master::invalidPinError(); }
        std::array<uint8_t, kMaxWrite + 1U> tx{};
        tx[0] = reg;
        std::copy(bytes.begin(), bytes.end(), tx.begin() + 1);
        return m_master.transfer(m_device, {tx.data(), bytes.size() + 1U}, {}, m_config.timeout_ms);
    }

    void delayMs(uint32_t ms) override { bus_master::sleepMs(ms); }

private:
    BusConfig m_config;
    mod_bus::I2cPortClaim m_claim; // declared first: released after the master closes
    bus_master::I2cMaster m_master;
    bus_master::I2cMaster::Device m_device;
};

} // namespace

void setBusBoard(const hw::Board &board, uint8_t closed_groups) noexcept
{
    g_closed_groups.store(closed_groups, std::memory_order_relaxed);
    g_board.store(&board, std::memory_order_release);
}

std::unique_ptr<Bus> openMasterBus(const BusConfig &config, core_os::Err &err, uint8_t instance,
                                   uint16_t *conflict)
{
    auto bus = std::make_unique<MasterBus>(config);
    uint16_t owner = 0;
    err = bus->init(instance, owner);
    if (conflict) { *conflict = owner; }
    if (err != core_os::kOk) { return nullptr; }
    return bus;
}

} // namespace mod_imu_bno055
