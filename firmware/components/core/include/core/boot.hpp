#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "core/core_config.hpp"
#include "core/link_service.hpp"
#include "core/link_settings.hpp"
#include "core/module_type.hpp"
#include "core/persistence.hpp"
#include "core/safe_mode.hpp"
#include "core/status.hpp"
#include "core_os/kv_store.hpp"

namespace core {

class Core;

// The boot, in three stages, so that nothing is sized from a saved setting
// before the crash counter has gone up:
//   (a) countBoot():   the safe-mode decision
//       loadBoot():    the NVS load and the link of this boot
//   (b) bootConfig():  CoreConfig from the saved settings
//   (c) construct Core, init(), boot(plan)
// main runs (a), opens the transport of `plan.link.running` (`fallBackLink()`
// when it fails) and then `bringUp()`, which is (b) and (c). vdev does the same; a
// native test that needs a stage of its own calls the same functions.

/// What stage (a) decided and loaded. `Core::boot()` consumes it: the saved
/// generation is read from NVS once.
struct BootPlan {
    core_os::KvStore *store = nullptr;
    SafeModeDecision safe{};
    persist::LoadedConfig config;
    LinkBoot link;
    size_t loaded_bytes = 0; ///< the internal heap `config` takes until the boot is over
    /// The board's pin groups this boot closes (`closedPinGroups()` of the
    /// PSRAM that came up); the link and the layout are checked with them.
    uint8_t closed_pin_groups = drivelink::hwcaps::pin_group::kAll;
};

/// Stage (a), first half, once per boot and before anything else: stores the
/// new crash counter, so that a crash anywhere after it counts
/// (`core.SafeModeEntered` when it enters safe mode).
SafeModeDecision countBoot();

/// Stage (a), second half, after NVS is up: closes the board's pin groups for
/// the PSRAM that came up (`core_os::psramMode()`), loads the newest complete
/// generation and decides the link (`bootLink()`; a saved trial is deferred in
/// safe mode and on an unconfirmed OTA image). A saved link that is not valid
/// on `board` with those groups closed reads as missing. `recovery` is the
/// board's recovery key at reset (multi_controller/D-170): the boot runs the factory link as a
/// trial. `store` must outlive the core.
BootPlan loadBoot(core_os::KvStore &store, SafeModeDecision safe, const drivelink::hwcaps::Board &board,
                  bool recovery = false);

/// A link trial ends in LINK_CONFIRM or in the config task's reboot. For a
/// trial whose config task never runs (no core or no link, or it hangs) main
/// asks this from its idle loop: true once nobody can end the trial and its
/// longest time and a margin have passed since `start_us`, so main reboots to
/// the confirmed link. Pure.
bool linkTrialAbandoned(const Core *core, bool trial, int64_t start_us, int64_t now_us,
                        const LinkTrialTimes &times = {});

/// Stage (a): both halves.
BootPlan prepareBoot(core_os::KvStore &store, const drivelink::hwcaps::Board &board);

/// The saved value of every system item, by item index of `type` (the default
/// where nothing is saved): what the next boot runs if nothing changes.
std::vector<uint32_t> savedSystemValues(const BootPlan &plan, const defs::TypeDesc &type);

/// The value of every system item this boot runs with: the saved one, but in
/// safe mode every `reboot_required` one is at its default, so a setting that
/// crashes the boot cannot crash safe mode too. The link is always `plan.link`'s.
std::vector<uint32_t> runningSystemValues(const BootPlan &plan, const defs::TypeDesc &type);

/// Stage (b): `base` with the running system settings applied, the record
/// table sized for the saved layout and the plan's pin groups closed.
CoreConfig bootConfig(const BootPlan &plan, const CoreConfig &base);

/// What `bringUp()` made. On failure `core` is null and `stage` is the
/// `core.InitFailed` stage (`kInitStageRegistry` or `kInitStageBoot`).
struct BringUp {
    std::unique_ptr<Core> core;
    Status status;
    uint32_t stage = 0;
};

/// Stages (b) and (c): a booted core, ready for `start()`. Records the free
/// internal heap first, for the RAM check of later settings.
BringUp bringUp(BootPlan plan, const CoreConfig &base, std::span<const ModuleType *const> types);

/// Stages (a) to (c).
BringUp bringUp(core_os::KvStore &store, const CoreConfig &base, std::span<const ModuleType *const> types);

/// The platform's error values that `startCore()` reports in `core.InitFailed`.
struct InitErrors {
    core_os::Err invalid_argument = 0; ///< a module type outside the table, or a failed registry
    core_os::Err invalid_state = 0;    ///< a failed boot or start
};

/// A target's startup: check that each of `types` is its generated
/// `defs::kTypeTable` entry, then `bringUp()` and `Core::start()`. A failure
/// reports `core.InitFailed` once and returns null:
///   - a type outside the table: (`invalid_argument`, `kInitStageRegistry`, its index);
///   - a failed registry: (`invalid_argument`, `kInitStageRegistry`, `Status::index`);
///   - a failed boot or start: (`invalid_state`, `kInitStageBoot`, 0).
std::unique_ptr<Core> startCore(BootPlan &&plan, const CoreConfig &base, std::span<const ModuleType *const> types,
                                InitErrors errors);


} // namespace core
