#include "module_catalog/module_types.hpp"

#include "mod_aux_link/module.hpp"
#include "mod_aux_link/types.hpp"
#include "mod_bus/modules.hpp"
#include "mod_imu_i2c/modules.hpp"
#include "mod_mock/modules.hpp"
#include "mod_motor/modules.hpp"
#include "mod_servo/modules.hpp"

namespace module_catalog {

const std::array<const core::ModuleType *, 16> kModuleTypes{
    mod_mock::kTypes[0],
    mod_mock::kTypes[1],
    mod_mock::kTypes[2],
    mod_mock::kTypes[3],
    mod_motor::kTypes[0],
    mod_motor::kHardwareTypes[0],
    mod_motor::kHardwareTypes[1],
    &mod_imu_i2c::kType,
    &mod_servo::kServoPwmType,
    mod_aux_link::kAuxTypes[0],
    mod_aux_link::kAuxTypes[1],
    mod_aux_link::kAuxTypes[2],
    &mod_aux_link::kAuxCascadePidType,
    &mod_bus::kSpiType,
    &mod_bus::kI2cType,
    &mod_aux_link::kAuxLinkType,
};

} // namespace module_catalog
