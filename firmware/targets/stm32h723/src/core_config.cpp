// The H723's CoreConfig (multi_controller/D-117, multi_controller/D-120). The limits keep their protocol
// defaults; the RAM estimate refuses a layout the heap cannot hold. Its module
// types are module_catalog's, shared with the S3.

#include "core_config.hpp"

#include "core/capture_service.hpp"
#include "core/core_link.hpp"
#include "core/group_service.hpp"
#include "core/link_settings.hpp"
#include "diag_reporter.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "drivelink/link.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/framing.hpp"

namespace target_stm32h723 {
namespace {

/// Task control blocks, timers and small driver state of what comes after
/// Core, as on the S3.
constexpr size_t kAfterCoreExtra = 4096;

} // namespace

core::CoreConfig coreConfig()
{
    namespace cw = drivelink::protocol::core_wire;
    core::CoreConfig cfg;
    cfg.board = &drivelink::hwcaps::kBoardWeactMiniStm32h723;
    // The board's link defaults: USB CDC, and the UART option on PD8/PD9 (multi_controller/D-173).
    static core::SystemTypeStorage system_type;
    cfg.system_type = &core::systemTypeFor(*cfg.board, system_type);
    cfg.group_entries_cap = cw::groupEntryCapacity(drivelink::protocol::kMaxPayload, core::kMaxGroupEntries);
    cfg.capture_refs_cap = cw::captureRefCapacity(drivelink::protocol::kMaxPayload, core::kMaxCaptureRefs);
    cfg.ram.stream_slot_bytes = drivelink::link::Link::streamSlotBytes(0);
    // The capture ring has its own region (captureUsesInternalRam() is false).
    cfg.ram.after_core_bytes = core::CoreLink::ramBytes() + diag::Reporter::ramBytes() + kAfterCoreExtra;
    return cfg;
}

} // namespace target_stm32h723
