# Firmware core

Core owns the device layout, module lifecycle, configuration transactions
and loop services. Both main controllers and the virtual device run the same
implementation. The wire contract is in
[core.md](../../../docs/protocol/core.md); the rules are the
[component rules](../CLAUDE.md) and the
[real-time rules](../../CLAUDE.md#real-time-and-lifecycle-constraints).

Sections: [source map](#source-map) ·
[boot and module lifetime](#boot-and-module-lifetime) ·
[pins and units](#pins-and-units) ·
[loop execution and safety](#loop-execution-and-safety) ·
[staging and paused actions](#parameter-staging-and-paused-actions) ·
[pending layout and persistence](#pending-layout-and-persistence) ·
[serial link](#serial-link) ·
[groups](#command-groups-subscriptions-and-receipts) ·
[sources](#cross-loop-sources) · [capture](#capture) ·
[test generation](#test-generation) · [OTA](#ota-ownership)

**Terms.** The *configuration caller* is the one context that serializes
configuration calls: on a device the `core_cfg` worker task. The *owning
loop* of an instance is the loop task that ticks it.

## Source map

| Change | Entry points |
|---|---|
| Lifecycle and module binding | [Core facade](include/core/core.hpp), [instance context](include/core/instance.hpp), [boot stages](include/core/boot.hpp), [boot](src/core.cpp), [wiring order](src/wiring_order.cpp) |
| Capacity limits and the RAM check | [System settings](../../../protocol/defs/system.yaml), [CoreConfig](include/core/core_config.hpp), [estimate](src/ram_estimate.cpp) |
| Platform configuration | [Kconfig](Kconfig) (the config task), [ESP-IDF translation and board](../../platforms/esp_idf/core/src/core_config_idf.cpp) |
| Pins and units | `CoreConfig::board`, a [hwcaps board](../../../hwcaps/README.md); see [Pins and units](#pins-and-units) |
| Serial link settings and trial | [Records and boot decision](include/core/link_settings.hpp), [trial](include/core/link_service.hpp) |
| Pending layout and parameters | [Layout validation](src/layout_validation.cpp), [pending copy](src/pending_layout.cpp), [parameter service](src/param_service.cpp) |
| Persistent state | [Blob codec](src/config_blob.cpp), [generation selection and commit](src/persistence.cpp) |
| Command ingress | [CoreLink](backend/freertos/src/core_link.cpp) (shared FreeRTOS, with [platform hooks](backend/freertos/include/core_link_platform.hpp)), [command service](src/command_service.cpp) and its [system](src/command_system.cpp), [layout and param](src/command_layout.cpp), [group](src/command_groups.cpp) and [describe](src/command_describe.cpp) commands |
| Loop execution and arming | [Tick](src/loop.cpp), [arm state](include/core/arm_state.hpp), [safety monitor](src/safety.cpp) |
| Loop services | [Groups](src/group_service.cpp), [sources](src/source_service.cpp), [capture](src/capture_service.cpp), [test generation](src/testgen_service.cpp) |
| Firmware updates | [OTA service](src/ota_service.cpp), [platform adapter](../core_os/include/core_os/ota.hpp) |
| Aux controller updates | [Aux update service](src/aux_update_service.cpp), [the job a node takes](include/core/aux_update.hpp) |

## Boot and module lifetime

`bringUp()` runs the boot in three stages. The ESP32-S3's `main` takes the
first one apart, because it needs the link before its UART and NVS after the
crash counter:

- `prepareBoot()` decides safe mode and stores the new crash counter
  (`countBoot()`), then loads the newest complete generation from storage,
  once, and decides the [link](#serial-link) (`loadBoot()`). Nothing that a
  saved setting sizes exists yet, so a setting that crashes the boot still
  reaches safe mode.
- `bootConfig()` applies the saved `reboot_required` system settings to the
  base `CoreConfig`. In safe mode it applies their defaults.
- Construct Core with that config, then `init()` and `boot(plan)`.

The steps of `boot()` and after:

1. **Layout.** Initialize the registry, then take the generation the plan
   loaded or the factory layout, which is the board's `default_layout`
   (multi_controller/D-89; a build with fewer loops keeps the first ones and
   their modules). A valid saved empty layout stays empty. The system
   instance has its own storage outside the layout.
2. **Records.** Validate the entries and build records with
   configuration-owned shadows.
   - Invalid entries can retain records for inspection. Unknown types and
     duplicate identities have no record and disappear on the next save.
   - An entry beyond capacity keeps an invalid record: the table is sized for
     the saved layout as well as for the limits.
   - In crash-loop safe mode the default limits run, the layout is judged by
     the saved ones, and configured records stay offline and editable without
     creating modules or loop tasks. Exiting safe mode clears the crash
     counter and leaves reboot to the caller.
3. **Instances.** Start the loop tasks with ticks gated, then create modules
   in stable dependency order, ties broken by layout index.
   - A failed loop or module leaves dependent instances unavailable while
     independent loops can start.
   - During its startup an instance binds all descriptor parameters, signals
     and inputs. Binding a parameter initializes its storage from the boot
     value.
   - Optional C++ interfaces resolve at startup through `queryInterface`.
4. **Tick order**, separate from creation order: a reference normally places
   its target first; one marked `RefTicksAfter` can put the actuator after
   its controller. Resolve sources and allocate cross-loop storage before
   enabling ticks.
5. **Start.** `start()` releases the gates. Repeated starts while running are
   idempotent. Construct a new Core after `stop()`.

Shared by both targets:

- [`startCore()`](include/core/boot.hpp) checks that each entry of the
  target's module list ([module_catalog](../module_catalog/README.md)) is its
  generated type-table entry, then runs `bringUp()` and `start()`. A failure
  reports `core.InitFailed` once, with the target's own error values
  (`InitErrors`) and the registry or boot stage, and returns null.
- `bootSummary()` ([core.hpp](include/core/core.hpp)) gives the counts and
  safe-mode flag of the diag Boot event (`diag::ReporterConfig::setBoot()`);
  a null core gives zeros.
- Motor, encoder and servo modules share the
  [local backend setup](include/core/local_hardware.hpp) after binding their
  own descriptor fields. It reports unset hardware and backend failures with
  the stages of each module's `InitFailed` contract.
- A module with output pins binds and applies their `drive` settings through
  [`PinDrives`](include/core/pin_drive.hpp): at open, after a reopen and in the
  change hook.

## Pins and units

Every entry's pins and units (its type's `pin_needs`, multi_controller/D-96)
go through the hwcaps `LayoutChecker` against the board's
[pin tables](../../../docs/boards/README.md). Core allocates the checker
once; boot and the config task share it (multi_controller/D-88).

An output pin's `drive` setting is checked after the claims: a level that the MCU
or the pin lacks is `DriveUnavailable` (pin_drive/D-16). A live SET is checked against
the running pin and against the pin a pending layout gives the instance.

- Units are explicit (`UnitRequired`, multi_controller/D-87).
- Outputs on `unsafe_at_reset` and `input_only` pins are refused
  (multi_controller/D-93).
- Each conflict has its own detail (multi_controller/D-91).
- The link must use the board's link pins. `closed_pins`
  ([pin set](../../../hwcaps/include/drivelink/hwcaps/pin_set.hpp)) closes
  the link's pins to modules.
- `closed_pin_groups` closes the board's pin groups that the PSRAM keeps.
  Boot sets it from `core_os::psramMode()` through `closedPinGroups()`:

  | PSRAM mode | Closed S3 groups |
  |---|---|
  | None (a build without PSRAM) | None |
  | Not found (looked for and absent) | `psram`: a chip of the other mode may be there |
  | Quad | `psram` |
  | Octal | Both |
  | A core no boot configured | All |

  So when the generic image finds no PSRAM, GPIO33–37 remain available for
  layouts. Host auto-allocation ranks pins in open groups last.

## Loop execution and safety

Each loop owns its modules' bound scalar storage. The configuration caller
owns layout, shadows and command scratch. UART RX hands off ordinary commands
through a preallocated queue. Time pings use the RX task directly, including
in safe mode ([timestamp contract](../../../docs/protocol/time.md)).

Group setpoints are also checked on the RX task, so `checkValue` compares
floats as integers. ESP-IDF pins a task to its current core the first time it
uses the FPU. If that were a loop's core, a stalled loop would hold back every
command, DISARM included, until the stall ended. Unpinned, the RX task still
serves DISARM, time pings and setpoints from the other core. The other commands
and the status stream need `core_cfg`, so a loop that stalls its core (core 0)
delays them.

- **Loop IDs** can be sparse. The persisted affinity translates to core 0,
  core 1 or `kNoAffinity` at creation. Under ESP-IDF, an initially unpinned
  loop can become pinned when the tick computes floating-point elapsed time.
- **Real-time guard.** Native real-time ticks wrap staging hooks, actions and
  module work in the [core_os guard](../core_os/README.md#tick-safe-operations-and-instrumentation).
- **CPU load** samples the idle counters once per status packet and handles
  counter wrap ([sampler](include/core/cpu_load.hpp)).

### The tick

1. Advance the heartbeat, even while paused. A paused tick ends here.
2. Observe arm transitions: reset inputs before releasing a new arm
   generation. Apply staged parameters. Service the action slot. A pause
   acknowledgement returns control before any further module access.
3. Process test-generator requests, group mailboxes and incoming source
   snapshots, and emit the generated sample.
4. Tick the modules in wiring order. Same-loop sources refresh immediately
   before each consumer.
5. Run the end-of-tick hooks.
6. Latch subscriptions, capture, and publish outgoing source snapshots, all
   before publishing the current tick's statistics.

**End-of-tick hook.** An instance that calls
`InstanceContext::wantEndTick()` in `start()` gets `Instance::endTick(t)`
after every module of its loop has ticked, in tick order and before the loop
latches its groups.

- The context includes the configured period and the runtime measured before
  the first hook.
- A paused tick runs no hook.
- The opted-in list is built at boot, and the hook follows the real-time
  rules of `tick()`.
- Hardware aux buses check their budgets there, and `link.aux` starts its
  exchanges there. The full tick, including the exchanges, still counts for
  overruns.

### Arming, faults and the monitor

- The configuration caller serializes ARM and fault acknowledgement. RX and
  diagnostics can disarm concurrently.
- The arm state, fault latch and disarm epoch use lock-free words. Interpret
  the two-word ARM timestamp only with a coherent state snapshot.
- The monitor owns heartbeat observations. It reads immutable boot-built loop
  and emergency lists, atomic state and bounded receipt snapshots.
- A failed receipt claim leaves the output unchanged. A successful zero
  timestamp means no frame has arrived. Contention alone cannot establish a
  timeout.
- Before acting on a timeout or stall, the monitor claims the exact arm
  generation it observed.
- Its stop gate serializes ARM commits with emergency force, which repeats
  while disarmed to cover stale releases. ARM and ACK_FAULT that meet the
  closed gate wait a bounded time and make every check again
  (`detail::boundedWait`). The disarm generation they compare with stays the
  one from before the wait, so a disarm at any point still cancels them.
- Concurrent emergency stops use hardware force or atomic state. Ordinary
  transition hooks run on the owning loop.
- Overflow diagnostic bits preserve active safety conditions when report
  slots fill.
- Install the diagnostic observer before enabling loops. Stop and fence
  monitor callbacks and detach the observer before releasing its storage.

**A lost transport** disarms from any context, its interrupt included:
`Core::disarm()` is lock-free and says whether it disarmed an armed core
(multi_controller/D-114). A command carries its connection
(`ConnectionGuard`):

- `CommandService::handle()` runs nothing and returns no reply for a closed
  one.
- Link RX records the disarm generation with each queued command. ARM compares
  it with the current generation before arming, so a disarm cancels queued ARM
  requests even when the core was already disarmed. ACK_FAULT and the
  disarmed monitor's stopping gate do not advance that generation. The
  native tests build the production CoreLink on the native Link and drive
  its command task by hand to check this path end to end.
- ARM and ACK_FAULT check again between taking the safety ticket and
  committing.
- SET and group CLEAR check at acceptance, including on the owning loop for a
  staged update. An update already accepted can finish after a loss.

**The emergency list.** The watchdog, loop-stall and Shutdown paths call
`emergencyStop()` on every running instance whose `TypeDesc::emergency_stop`
is set: every `actuator.*` type implicitly, and any other type whose YAML
sets `emergency_stop: true`
([definitions](../../../docs/protocol/definitions.md#type)). Such a type
keeps the `emergencyStop` concurrency contract of an actuator: the call can
come from the monitor while the owning loop ticks, so it uses hardware force
or atomic state, and a stale release on the loop never undoes it.

## Parameter staging and paused actions

Validate a complete batch before applying it. Each batch belongs to one
domain: system and live loop settings, running instances on one loop, offline
shadows, or pending configuration. A live rate change restarts the timer on
the configuration caller and rolls back if restart fails.

**Staging.** Running-instance writes cross a single slot
(`Empty → Filling → Ready → Applying → Applied`):

- After three periods plus 5 ms, the caller can withdraw an unclaimed batch
  with a definite no-effect outcome.
- Once the loop claims it, the caller waits for completion, copies applied
  values into shadows under the mutex, releases the slot, and marks
  persistent changes dirty.
- Reads use shadows. The loop never waits for their publication.

**Paused actions** transfer control through a fixed per-loop slot
([action buffers](include/core/action.hpp)). After the pause is
acknowledged, a successful action may propose updates to its own parameters:

- Validate the entire update list (uniqueness, type, range, armed
  restrictions and writability) before changing bindings or shadows.
- Reject structural, read-only and hooked parameters.
- Set the configuration dirty before releasing the pause.
- Loop actions cannot use this path.

While armed, the core refuses a paused action (`Armed`, `LockedWhileArmed`):

- on a real-time loop;
- on any loop where an instance called
  `InstanceContext::refusePauseWhileArmed()` in its `start()`. The `link.aux`
  node does, since a pause stops its frames and its aux would trip its
  watchdog. The flag is per loop, set at boot by the instances that started.

Disarmed, the pause runs.

## Pending layout and persistence

**The pending copy** is created lazily from the configured records.

- Validate the whole layout after each edit using the boot validator. Roll
  back an edit if its changed entry fails or a previously valid entry becomes
  invalid.
- Added instances and reboot-required parameters use pending values. Live
  values come from configured records. The system instance has no pending
  layout entry.
- The copy also holds the `reboot_required` system settings, starting from
  the values loaded at boot (in safe mode the saved ones, not the defaults
  that run). These settings have no bound storage: the system shadow holds
  the running value, and SAVE writes the pending one.
- `CoreConfig::configure_system` turns them into limits: each edit validates
  the layout after it against the new settings and the layout before it
  against the old ones, so a setting cannot drop below what the pending
  layout uses, and raising a limit and using it fit in one pending session.
- DISCARD returns to the boot-loaded values even after a SAVE, like the
  layout.
- For tests, `CoreConfig::system_type` adds such a setting, and
  `configure_system = nullptr` fixes the limits.

**Limits and RAM.** The `limits.*` settings are such settings
(`configureLimits()`).

- Each edit also compares counts with the pending limits, apart from the
  validator: an entry that is invalid for another reason still counts, so the
  boot never cuts it off.
- Then `estimateRam()` must stay within the internal heap that `bringUp()`
  found free before Core, minus a reserve, unless the edit needs no more than
  before.
- The estimate covers the group slots, the loops with their stacks, records,
  sources and stream slots, each registered module's RAM allowance (1,536
  bytes by default), and what the platform allocates after Core from Kconfig
  (CoreLink, the diag reporter, the capture ring without PSRAM).
- It is never checked at boot: a saved layout boots, and if it cannot, the
  crash counter leads to safe mode.
- Measure a new per-group, per-loop or after-Core allocation and add it to
  [the estimate](src/ram_estimate.cpp).

**SAVE** writes instance and system blobs to the alternate generation slot,
then the layout blob as its commit record. Only then does it clean up removed
namespaces.

**Load** requires a valid layout and matching generation for every required
blob, including the system.

- Fall back to the other complete slot before factory defaults.
- Ignore retired and nonpersistent items, default missing or invalid values,
  and clamp valid numeric values to current limits.
- Layout format 3 stores the device name in the commit record. Format 2 loads
  with an empty name.

**REVERT** reapplies saved live values through the parameter service in
single-domain batches and restores the name after those batches succeed. The
configuration caller owns the writable name. CoreLink injects the immutable
device identity from the factory MAC, and native callers supply a stable ID.

**Factory reset** erases the configuration namespaces, drops a saved link
trial and leaves reboot to the caller.

## Serial link

The board file declares its default transport and its UART option
(multi_controller/D-169). `link.transport` picks the running one at boot from
the transports the board offers.

- A UART link reserves its running and saved pins; a USB link leaves them to
  modules.
- A board with no UART option refuses every link setting
  (`UartSettingsUnavailable`), and a transport the board does not offer is
  refused as `TransportUnavailable`.
- GET_INFO identifies the board and the running transport. Describe
  enumerates the running registry plus system and loop, and the descriptor
  hash uses that same type set.
- `systemTypeFor(board)` builds the running system descriptor with the
  board's link defaults (multi_controller/D-173); the board's own system type
  does not count as a descriptor override, so the hash stays the generated
  one.

**Records.** The
[link settings](../../../docs/protocol/core.md#link-settings-and-trial) are
system settings whose values live in their own storage namespace, `link`, not
in the generations: `conf_a`/`conf_b` hold the confirmed link by its own
generation, and `trial` one record with its state (none, armed, used).

- The records are format 2, with the transport byte; a format-1 record reads
  as missing.
- A configuration erase leaves the namespace alone.
- Every write is a single blob and the order makes each power loss safe: SAVE
  arms the trial after the layout commit, `bootLink()` marks it used before
  it returns, and LINK_CONFIRM writes the other confirmed slot, reads it back
  and only then closes the trial record.

**Boot.** `loadBoot(..., recovery)` yields `BootPlan::link`. The caller opens
its transport on `link.running` and calls `fallBackLink()` after a failure
until one opens.

- The pin checks of the pending layout and of the running config close the
  running, staged, confirmed and saved link pins of every UART link to
  modules (`CoreConfig::closed_pins`).
- A saved link reads as missing when the board does not offer its transport,
  or its UART pins are not a valid pair for it (`hwcaps::isValidUartLink`) or
  are in a closed pin group.

**The trial.**

- Its window is 30 s for a rate change and 120 s for a change of pins or
  transport. A change between two USB links (`LinkSettings::needsTrial()`
  false) is no trial: SAVE writes it as the confirmed link at once.
- `recovery` (the H723's K1 gesture, multi_controller/D-170) runs the board's
  factory link as a trial and stores nothing: LINK_CONFIRM makes it the
  confirmed link, and a timeout or reset returns to the confirmed one. A
  saved change not tried yet is dropped at the recovery boot (or, if that
  write fails, by the confirmation).
- `LinkService` holds the running link and the trial's deadline
  (`CoreConfig::link_trial`). The caller polls `Core::serviceLink()` from the
  config task: the first call after the deadline disarms and reports, and one
  half a second later returns true, which means reboot now. `trialActive()`
  is an atomic that the ARM gate reads.
- `linkTrialAbandoned()` (`core/boot.hpp`) is the mains' last guard: a trial
  still running 10 s after the longest window means reboot.

## Command groups, subscriptions and receipts

- **Storage.** Allocate two resolved binding tables per group and
  configuration scratch before operation, one allocation per group slot
  (about 4 KB), so a large pool needs no large contiguous block. Normalize
  group capacity against both configuration and transport payload size.
- **Tick.** The owning loop swaps configuration and consumes commands before
  module ticks, then latches subscriptions afterward. Configuration owns LIST
  shadows.
- **Claims.** Tick, RX and transport each make a single atomic ownership
  attempt per slot and never wait for it. Configuration (CONFIG, SUB_ENABLE,
  CLEAR) waits a bounded time for the slot, spinning and then sleeping so a
  holder preempted on its core can finish (`detail::claimWait`, shared with
  capture), and answers `StagingBusy` only when it stays held.
- **Routing.** Recheck loop routing after claiming a slot. Rebinding across
  loops hands off through the old owner. Configuration uses a separate
  ready/applying/applied handshake with definite withdrawal before claim.
- **Telemetry.** A busy slot can skip a sample. A new sample replaces an
  unsent one, but a transport may already hold the prior epoch.
- **Receipts.** Only the owning loop writes input values and their optional
  receipt timestamps. Value frames carry validated post-ARM RX times.
  Keepalives leave input receipts untouched. Generated values record their
  actual write time. Arm transitions reset inputs and receipts together,
  allowing a controller to require a fresh value after a mode change.

## Cross-loop sources

- Bind a source through `bindSource` so the sample and its generated value
  and age signals share a binding. Missing or failed producers yield invalid
  samples.
- Same-loop source edges affect tick order independently of creation order.
  Each tick entry caches the consumer index for its bindings.
- Deduplicate cross-loop refs per ordered producer/consumer pair. Each pair
  owns three preallocated arrays: producer and consumer exclusively own their
  back and front arrays and exchange complete snapshots through an atomic
  middle index with a dirty bit. Neither retries.
- The consumer keeps its last snapshot and updates its age from the
  producer's tick-start timestamp. Freshness means a new snapshot was
  acquired. Arm transitions preserve source storage.
- Only cross-loop values consume pair capacity. The three packed arrays use
  12 bytes per distinct value before timestamps and binding metadata.
- Valid age saturates at `0xFFFFFFFE` microseconds. Invalid samples use
  `0xFFFFFFFF`.

## Capture

One device-wide capture uses a ring allocated at CONFIG and retained until
reconfiguration or destruction. Groups and capture share signal resolution.

- **Loop side.** The owning loop samples only in Armed or Triggered, after
  subscription latching, and alone advances the capture to Triggered and
  Done. A failed single-attempt claim during a concurrent ABORT marks the
  capture irregular. The loop publishes Done before the pending-event flag,
  and the configuration caller consumes that event once.
- **Configuration side.** CONFIG and ARM reject an active capture before
  contending for its slot. CONFIG, ARM and ABORT use bounded acquisition.
  Publish Armed with release ordering after preparing the ring and releasing
  the claim. TRIGGER sets an atomic request.
- **Readers.** STATUS reads the trigger timestamp only after acquiring
  Triggered or Done. READ accesses the completed ring in Done.

## Test generation

Allocate one slot per loop capacity entry and route by running loop ID,
including sparse IDs.

- **Requests.** The configuration caller binds the target and publishes START
  with its arm generation. The loop claims START or STOP before group command
  consumption and acknowledges after the generation step. A ready request can
  be withdrawn with no effect. A claimed request completes definitively.
- **Ownership of the target.** While generation owns it, groups suppress that
  input and its receipt but continue applying other entries and feeding the
  watchdog. After termination, suppress queued commands received at or before
  the termination boundary even if a mailbox was busy. Switching targets
  preserves the old target's boundary. Arm transitions clear the gates. A
  stale generation cannot resume.
- **Status.** Readers take bounded sequence snapshots of atomic words and
  check the arm generation before reporting an active run. The loop marks its
  terminal snapshot pending before publishing Done; START is refused until
  the configuration caller has consumed that event. STATUS remains
  authoritative if delivery fails.
- **Capture.** The first emitted sample requests capture's same-loop start
  trigger, consumed on the next due recording sample. Repetitions restart
  waveform phase without retriggering capture, which continues after
  generation ends.

## Aux updates

The [contract](../../../docs/protocol/aux-update.md) has the ops and refusals.
`AuxUpdateService` (`Core::auxUpdate()`) owns the one `AuxUpdateJob` of the
device.

- **The job** holds a 2 KB ring for the image's bytes, a 1 KB request buffer and
  the progress. It is allocated at boot, and only when a running instance offers
  `kAuxUpdateInterface`; that type's `shared_ram_bytes` counts it once in the RAM
  estimate.
- **Two threads.** The configuration caller resets the job, appends bytes and
  requests FINISH or ABORT; the node's loop consumes the bytes and sets the
  state. The handoff is atomics only.
- **A node** implements `AuxUpdateNode`: `auxUpdateFit()` checks the image
  against its bus (and for a recovery the bus's wiring), and `startAuxUpdate()` hands its loop the job.
- **ARM** is refused while a job is active, which starts in BEGIN, before the
  loop has seen it.

## OTA ownership

The [OTA contract](../../../docs/protocol/ota.md) has the mutation
exclusions, recovery and response bodies.

- The configuration caller owns the transaction and its heap-resident
  scratch, the boot selection and the ARM gate. The platform adapter
  validates and prepares the inactive image.
- FINISH checks the staged app descriptor against the live board before the
  adapter validates the image. The prefix scratch lives on the heap with
  Core.
- Only an explicit system reboot commits boot selection, after its reply
  drains and immediately before restart. Other reset paths skip commit.
- Keep the atomic ARM gate independent of loop ticks. It covers an active or
  failed transaction, uncertainty about the selected boot slot, and a pending
  running candidate. ABORT cannot undo an already selected image.
