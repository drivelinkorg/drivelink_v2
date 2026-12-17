// The H723's CoreConfig and module types (D-117, D-120). The limits keep
// their protocol defaults; the RAM estimate refuses a layout the heap cannot
// hold.

#include "core_config.hpp"

#include <array>

#include "core/capture_service.hpp"
#include "core/core_link.hpp"
#include "core/group_service.hpp"
#include "core/link_settings.hpp"
#include "diag_reporter.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "drivelink/link.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/framing.hpp"
#include "mod_aux_link/module.hpp"
#include "mod_aux_link/types.hpp"
#include "mod_bus/modules.hpp"
#include "mod_imu_bno055/modules.hpp"
#include "mod_mock/modules.hpp"
#include "mod_motor/modules.hpp"
#include "mod_servo/modules.hpp"

namespace target_stm32h723 {
namespace {

/// Task control blocks, timers and small driver state of what comes after
/// Core, as on the S3.
constexpr size_t kAfterCoreExtra = 4096;

// The pin types (M10a) run on the STM32 TIM backends
// (firmware/platforms/stm32/module_adapters); the bus types, the aux link
// and the IMU (M11) on bus_master (firmware/platforms/stm32/bus_master).
const std::array<const core::ModuleType *, 16> kModuleTypes{
    mod_mock::kTypes[0],          mod_mock::kTypes[1],          mod_mock::kTypes[2],
    mod_mock::kTypes[3],          mod_motor::kTypes[0],         mod_motor::kHardwareTypes[0],
    mod_motor::kHardwareTypes[1], &mod_imu_bno055::kType,       &mod_servo::kServoPwmType,
    mod_aux_link::kAuxTypes[0],   mod_aux_link::kAuxTypes[1],   mod_aux_link::kAuxTypes[2],
    &mod_aux_link::kAuxCascadePidType, &mod_bus::kSpiType,      &mod_bus::kI2cType,
    &mod_aux_link::kAuxLinkType};

} // namespace

core::CoreConfig coreConfig()
{
    namespace cw = drivelink::protocol::core_wire;
    core::CoreConfig cfg;
    cfg.board = &drivelink::hwcaps::kBoardWeactMiniStm32h723;
    // The board's link defaults: USB CDC, and the UART option on PD8/PD9 (D-173).
    static core::SystemTypeStorage system_type;
    cfg.system_type = &core::systemTypeFor(*cfg.board, system_type);
    cfg.group_entries_cap = cw::groupEntryCapacity(drivelink::protocol::kMaxPayload, core::kMaxGroupEntries);
    cfg.capture_refs_cap = cw::captureRefCapacity(drivelink::protocol::kMaxPayload, core::kMaxCaptureRefs);
    cfg.ram.stream_slot_bytes = drivelink::link::Link::streamSlotBytes(0);
    // The capture ring has its own region (captureUsesInternalRam() is false).
    cfg.ram.after_core_bytes = core::CoreLink::ramBytes() + diag::Reporter::ramBytes() + kAfterCoreExtra;
    return cfg;
}

std::span<const core::ModuleType *const> moduleTypes() { return kModuleTypes; }

} // namespace target_stm32h723
