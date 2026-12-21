#pragma once

#include "drivelink/protocol/app_descriptor.hpp"
#include "fw_update/descriptor_check.hpp"
#include "fw_update/flash.hpp"
#include "fw_update/journal.hpp"

#include <cstdint>
#include <span>

namespace fw_update {

/// What the loader's platform supplies to the engine.
class Platform {
public:
    virtual ~Platform() = default;
    /// The app's initial stack pointer and reset vector are usable.
    virtual bool vectorValid(uint32_t initial_sp, uint32_t reset_pc) const = 0;
    /// Called often during long work (a hardware watchdog may be running).
    virtual void kick() {}
    /// Called before each 128 KB sector of Backup, Program or Rollback.
    virtual void progress(Phase phase, uint8_t sector) { (void)phase; (void)sector; }
};

struct EngineConfig {
    uint8_t mcu_kind = 0;   ///< The descriptor's MCU kind that this loader accepts.
    uint16_t board_id = 0;  ///< The descriptor's board id that this loader accepts.
    StoreLayout layout;
};

/// Why the loader holds instead of launching.
enum class Hold : uint8_t {
    None = 0,
    NoApp,          ///< Internal flash has no valid vector table.
    CorruptImage,   ///< The installed image fails its CRC or a restore failed.
};

struct BootDecision {
    bool launch = false;
    Hold hold = Hold::None;
    /// The image in internal flash changed during this boot (install or
    /// rollback). The loader resets its startup-failure counters.
    bool image_changed = false;
    /// The journal could not be read; the engine only checked the vector table.
    bool journal_unavailable = false;
    /// The journal showed an install or rollback that a reset cut short and
    /// this boot resumed: Backup, Program or Rollback, and the 128 KB sector it
    /// resumed at. Idle when the boot resumed nothing (M9c, multi_controller/D-154). Program with
    /// the sector past the image is also what a twice-failed Trial record leaves.
    Phase resumed_phase = Phase::Idle;
    uint8_t resumed_sector = 0;
    BootState state;  ///< The state the engine ended with.
};

/// One boot's work: resume or start an install or rollback, check the
/// installed image, and decide whether to launch. Every step is journalled
/// before and after it runs, so a reset at any point resumes at the next
/// boot. `scratch` is at least 256 bytes, a multiple of 256 and of the app
/// flash program unit.
BootDecision runBoot(AppFlash& app, Store& store, const EngineConfig& config, Platform& platform,
                     std::span<uint8_t> scratch);

/// The bytes of the image in internal flash: the end of the last program
/// unit that is not erased. Used for images flashed outside the loader.
bool usedAppSize(AppFlash& app, uint32_t& size);

}  // namespace fw_update
