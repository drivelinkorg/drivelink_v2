// The device's bus: the shared I2C master adapter (bus_master_bus.cpp). The
// native tests link their own openBus() (fake_imu_bus.cpp) instead.

#include "mod_imu_bno055/bus.hpp"

namespace mod_imu_bno055 {

std::unique_ptr<Bus> openBus(const BusConfig &config, core_os::Err &err, uint8_t instance, uint16_t *conflict)
{
    return openMasterBus(config, err, instance, conflict);
}

} // namespace mod_imu_bno055
