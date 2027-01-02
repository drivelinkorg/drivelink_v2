# libdrivelink

The C++23 client library for DriveLink devices: sessions over serial, TCP or an
agent, typed service calls, discovered device state and the workflows built on
them. For changes to execution or lock ownership, see the
[library rules](CLAUDE.md).

## API

| Caller needs | API |
|---|---|
| Own a serial/TCP connection, receive events, track time or close outstanding work | [Session](include/drivelink/session.hpp) |
| Issue a typed device operation or submit it for asynchronous completion | [Client](include/drivelink/client.hpp), [completion and cancellation](include/drivelink/async.hpp), [result types](include/drivelink/types.hpp) |
| Handle a failure or a refusal | [Error](include/drivelink/error.hpp) |
| List serial ports, find agents or connect through one | [Ports](include/drivelink/ports.hpp), [agent discovery](include/drivelink/discovery.hpp), [agent API](include/drivelink/agent.hpp) |
| Discover modules and follow configured, pending and runtime state across updates | [DeviceModel](include/drivelink/model.hpp) |
| Export, validate, plan, apply or verify a declarative configuration | [Config model](include/drivelink/config.hpp) |
| Plan hardware assignments | [Planning metadata](include/drivelink/planning.hpp), [allocation](include/drivelink/allocation.hpp) |
| Pull high-rate telemetry or supply commands from a control loop | [Subscription buffers](include/drivelink/buffers.hpp), [managed commands](include/drivelink/command.hpp) |
| Change the host link's rate, pins or transport with a trial, or confirm one | [Link workflow](include/drivelink/link.hpp) |
| Prepare an image, update a device or reconcile an interrupted update | [OTA workflow](include/drivelink/ota.hpp) |
| Update an aux controller's firmware through its main | [Aux updates](include/drivelink/aux_update.hpp) |
| Map device time to host time | [Time](include/drivelink/time.hpp) |
| Measure a step response and suggest gains | [Tuning](include/drivelink/tuning.hpp) |

Installed CMake consumers use `find_package(drivelink REQUIRED)` and link
`drivelink::drivelink`.

## Open and discover

```cpp
#include <drivelink/client.hpp>

drivelink::Session session("tcp://127.0.0.1:8765");
drivelink::Client client(session);
auto info = client.info();
auto types = client.types();
```

- **`info()` first.** It checks the peer's core protocol version and negotiates
  the payload limit.
- **Descriptors.** Discover them from the device even when its descriptor hash
  differs. Use discovered item types and enum entries to interpret raw result
  slots: [`decodeValue`, `parseValue` and `scalarRange`](include/drivelink/types.hpp)
  turn a slot into a value, parse a value from text, and give the range a
  numeric type can hold.
- **SET** returns the actual applied values and whether they require reboot.
- **Endpoints.** A direct Session accepts serial endpoints and numeric IPv4 TCP
  endpoints. [Port enumeration](include/drivelink/ports.hpp) lists adapters
  without opening them; a busy port is detected on open.

**Serial rate**

- A serial endpoint opens at `SessionOptions::baud`, 921600 unless set, and
  opening sends nothing.
- `kBaudAuto` finds the rate instead. GET_INFO goes out at `last_baud`, at 921600
  and at the other
  [link rates](../../protocol/include/drivelink/protocol/link.hpp), round after
  round until a device answers or `detect_timeout` ends (5 s, about three
  rounds; then `Timeout`). The first round asks twice at its first rate, so a
  lost frame costs 0.2 s and not a whole round of about 1.8 s. The port stays
  open throughout.
- A device of another core version refuses the request, and the constructor throws
  `Protocol` with `peer_version`. At a fixed rate or over TCP the first request,
  such as `info()`, throws it.
- **`update_mode`** accepts a device of an older core version that the library can update
  ([list](../../docs/protocol/ota.md#devices-of-older-core-versions)). `info()` then returns with `update_only` set. Only
  GET_INFO, OTA, DISARM, REBOOT and REBOOT_TO_LOADER work, and anything else throws `Usage` unsent. Call `info()` first, and
  again after a reboot, which can change the version. `otaUpdate()` sets it by itself. `updatesCore()` tells whether a version is one of them.
- `detect_with_disarm` searches with DISARM instead, for a session opened to
  disarm: a device whose config task is starved answers only that. The answered
  probe has disarmed the device. A failed search that sent one sets
  `outcome_unknown`, unless a device of another core version refused it.
- `Session::baud()` is the rate in use; keep it as the next `last_baud`.
- Opening blocks for up to `detect_timeout`, so do it off a UI thread.
- On Linux a session takes a shared lock on its serial port. A program that flashes the board takes the whole lock, so neither starts while
  the other runs. Only a session with `detect_with_disarm` opens the port all the same: DISARM during a flash
  spoils it, and it has to be done again.

**Agent connections** ([contract](../../docs/protocol/agent.md))

- Resolve a typed hostname with `resolveTcpEndpoint` and set
  `SessionOptions::agent` to an `AgentHello` identifying the device and client.
- Use `listAgentDevices` for a lobby query.
- [Agent discovery](include/drivelink/discovery.hpp) blocks for its browse
  window, so call it off the UI thread.

## Requests, failure and recovery

- Use each synchronous Client from one caller and keep the Session alive for its
  dependents.
- Synchronous operations throw [Error](include/drivelink/error.hpp). A device
  refusal carries result, detail and request context. Inspect `peer_version` for
  a version mismatch, `os_error` for an open failure and `boot_changed` for an
  observed reboot.

| Situation | Caller action |
|---|---|
| Eligible idempotent read times out | The library can retry with a fresh sequence ID. Some reads, including test-generator STATUS, have no automatic retry |
| Submitted mutation times out, disconnects or receives a malformed reply | Inspect `outcome_unknown` and reconcile with device state before deciding whether another action is needed. A local preflight failure occurred before submission |
| OTA WRITE needs retransmission | Repeat only identical bytes at the same offset. Reconcile uncertain BEGIN, FINISH and CONFIRM through STATUS. Issue REBOOT once |
| Ordinary core request IDs are exhausted | Reconnect. By default a timed-out ID stays retired for the connection. Long-lived agent links can opt into reuse after `retire_quarantine`. Emergency DISARM can use a retired ID when no free ID remains |
| DISARM fails with `outcome_unknown` after its reply arrived | Every ID had been lost on an earlier DISARM, so the reply may be an old one's. The new DISARM was sent: check the arm state, then reconnect |
| An agent command times out | `outcome_unknown` is false for a read (the device and client lists), and when the command was still queued: it is dropped and the agent never sees it |

**Asynchronous work**

- Capture inputs by value and use the temporary Client only inside the callable.
  Waiting there for another service task or dispatcher callback can deadlock.
- Supply a FIFO application dispatcher or use the default callback executor.
  Keep the dispatcher and callback state alive through delivery.
- An accepted operation delivers exactly one completion, including cancellation
  or close. Overload can reject admission before a handle is returned.
- Destroying a handle leaves the operation running. Explicit cancellation stops
  waiting and cannot undo a submitted mutation.
- Use `disarmAsync()` for emergency disarm. When a DISARM overtakes ARM requests
  waiting in the same session's transport queue, those requests complete with
  `ErrorKind::Cancelled` and `outcome_unknown == false`. A write that already
  started follows normal device reply handling.
- Session close is idempotent and can finish without pumping the application
  dispatcher.

## Snapshot readiness and event loss

```cpp
#include <drivelink/model.hpp>

drivelink::DeviceModel model(client);
auto snapshot = model.snapshotShared();
if (snapshot->connected && snapshot->ready) {
    // Read this immutable generation's descriptors, layouts and parameters.
}
```

- **Construction** negotiates and loads discovery data. The model retains the
  Session reference beyond construction, so the Session must outlive it.
- **Snapshots** stay valid after later publications. A retained snapshot alone
  cannot establish that the current device is ready.
- **Consistency.** Discovery spans several device requests. Coordinate writers
  if a stable cross-request view is required.
- **Refresh.** After SET or a layout change, `refreshConfigAsync()` refreshes
  configured/pending layouts and parameter values (the system's as
  `system_params` and `pending_system_params`) against the current boot's
  descriptors. Use a full reload after rename or REVERT to refresh identity.
- **Boot** invalidates readiness and managed traffic. The model reloads if the
  link remains open. After disconnect, reconnect explicitly.

| Delivery path | How to detect incomplete data |
|---|---|
| Session events | `nextEvent()` drains the bounded queue. Overflow drops the oldest frame and increments `droppedEvents()`. Observers do not consume this queue |
| Agent events | `nextAgentEvent()` has a separate bounded queue and `droppedAgentEvents()`. Device telemetry cannot evict lease or closing events from this queue |
| Model notifications | Inspect `notification_losses`, `malformed_events` and reload failures. Reconcile the current generation before acting on stale state |
| Subscription buffers | `dropped()` counts ring overflow and `malformed()` counts invalid frames. Track wire counter gaps separately |

## Declarative configuration

See the [CLI workflow](../cli/README.md#declarative-configuration) for file
handling and reboot orchestration.

- **Pure functions.** These accept a snapshot and perform no device I/O or file
  parsing.
  - `exportConfig` builds a typed `DeviceConfig` from the configured view by
    default. Select `pending` to export the view that will be saved.
  - `validateConfig` reports issues by config path.
  - `planConfig` returns the intended diff and ordered operations against the
    effective pending layout. Plan writes to newly added entries use labels
    until the device allocates their IDs.
- **Parameters.** `ConfigParams` uses flat descriptor names. Supply a scalar's
  input path when available for more precise errors.
- **Matching.** The library matches layout entries by label and treats omitted
  and explicitly empty sections differently. Patch mode preserves inherited
  entries, including when resetting defaults on declared entries.

**`applyConfig`**

- It takes a current snapshot from the same Client and uses a fresh status frame
  to check that the device is disarmed and has no unsaved edits.
- The caller coordinates other writers and handles the agent lease before apply.
- The result exposes the accepted operation count, SAVE outcome, verification
  and rollback. It also reports the planned diff and whether those changes need
  a reboot, using the baseline after any requested discard.
- If planning fails after a successful discard and revert, the earlier edits
  remain discarded and the requested config is unapplied.
- Live-only verification checks that instances running at that baseline or
  receiving a parameter write are running afterward.
- If a mutation's outcome is uncertain, read the device and re-plan before
  retrying.

**Verification**

- `verifyConfig` also accepts a freshly loaded snapshot after reboot. Pass the
  earlier diagnostics to report new entries and enable the running-state
  check when verifying a reboot. New entries are codes that became active, and
  record or counter codes that occurred for the first time. A latched code
  that already cleared is not reported.
- `Client::waitForFreshStatusAtDeviceRate()` uses the live status rate to bound
  the wait for a fresh frame with room for scheduling delays.

## Telemetry and command producers

Attach a buffer using the epoch and generation returned by configuration:

```cpp
auto configured = client.subConfigure(group, loop, divider, refs);
auto buffer = session.subscribeBuffer(group, configured.epoch, refs.size(),
                                      2048, configured.generation);
drivelink::GroupSample sample;
while (buffer->pop(sample)) {
    // Consume the sample before the next pop overwrites it.
}
```

- Use `latest()` for a recent sample or `pop()` for ordered draining. Both are
  bounded and can return false on contention or no data.
- Boot, replacement and clear invalidate the old attachment.
- For low-level command sends, successful queuing is local acceptance. The
  stream has no peer acknowledgement.

**Managed command groups**

- Create one while disarmed and supply finite hold values. One producer writes
  values or raw bits. Check the return value for local refusal.
- A NaN passed to `write()` selects the supplied hold, infinity is rejected, and
  `writeBits()` requires valid bits.
- Arm explicitly.
- Before a mode change, call `discardQueued()` to invalidate producer and
  pending TX values. Already-transmitted frames cannot be recalled.
- By default the Session sends prefix-only keepalives at one third of the
  watchdog interval. A keepalive does not supply a fresh setpoint. Set
  `keepalive=false` when loss of the producer loop must stop watchdog feeding,
  as in ros2_control.
- Stopping managed traffic leaves the watchdog active. Request DISARM explicitly
  for an immediate stop.

## Time

See the [time contract](../../docs/protocol/time.md).

- Check validity, uncertainty and boot generation before using mapped
  host-monotonic times.
- Buffered data retains its receive-time generation. Irregular captures cannot
  reconstruct valid per-row timestamps. `captureData()` refuses a STATUS larger
  than GET_INFO's `capture_capacity` or with a trigger outside its samples.
- Agent sessions compose the agent clock fit with the device model. A fit marked
  valid with unusable numbers is refused; the previous one then ages out.
- Disable periodic time when taking explicit measurements.

## Firmware updates

See the [recovery contract](../../docs/protocol/ota.md).

- `Client::otaUpload` uploads and prepares. Use `otaUpdate` for the complete
  workflow, or classify the running candidate explicitly before confirmation.
- A reboot reply acknowledges acceptance only. Verify the running ELF identity,
  boot slot and negotiated core version, confirm only the matching candidate,
  then recheck.
- Read `readOtaHealth()` before the upload and give it to `confirmOtaCandidate()` in the candidate. It holds back the
  automatic confirmation for [what the update lost](../../docs/protocol/ota.md#what-holds-back-the-confirm) (`HeldBack`, with the
  reasons in `holds`), and only the user may lift that (`allow_held`).
- A failed or cancelled `otaUpload` reads STATUS and aborts only its own upload
  (same size and SHA-256). Another client's is left alone, and so is everything
  when STATUS can't be read: inspect it before deciding whether to abort, since
  a staged upload blocks ARM.

## Aux updates

See the [contract](../../docs/protocol/aux-update.md).

- `auxUpdate` runs the whole update on a Client and blocks its caller until the
  new app answers. `progress` is called with each STATUS and cancels by
  returning false.
- An error or a cancel aborts the update. The next one with the same image
  goes on where it stopped.
- Check `auxVersionMatches` before offering an image: an aux of another version
  than the main's blocks ARM.
- `auxUpdateProblem` puts an Error STATUS in words.

## Link settings

A saved link change runs once after a reboot and reverts unless it is confirmed
([contract](../../docs/protocol/core.md#link-settings-and-trial)).

1. `stageLink()` and SAVE prepare it.
2. `expectLinkTrial(linkState(client))` records what the reboot should lead to.
3. After REBOOT, `followLinkTrial()` reconnects, confirms and returns the
   outcome (`Confirmed`, `Reverted`, `NotReachable` and others), the rate it
   found and the last state.

- A caller with its own connection calls `settleLinkTrial()` on it, or
  `confirmLinkTrial()` when it only knows the device ID.
- LINK_CONFIRM goes out once, to the right device in its trial. A lost reply is
  settled by reading, and another one follows only after a read showed that the
  trial still runs.
- Opening a serial port can reset a board and so end its trial: do not open it
  more often than needed.
- `LinkSettings::transport` (multi_controller/D-169) switches between a board's
  USB CDC and UART links. Follow a change of transport with `followLinkTrial()`
  on the new transport's endpoint, where a revert shows as `NotReachable`.
- `uartLinkPins(snapshot)` ([model.hpp](include/drivelink/model.hpp)) gives the
  pins the running and next UART links hold.

## Offline tuning

Use `stepMetrics` for step-response measurements, `fitFopdt` for open-loop
identification and `simcPi` for suggested gains. Check the optional metrics, fit
quality, settling and problem fields before consuming results.

## Planning metadata

`drivelink/planning.hpp` holds typed configuration descriptors and resource
requirements for host planning. Load them with the
[host configuration file library](../config_yaml/README.md#planning-catalogue).
An installed SDK consumer can use the typed data without a JSON library.

- `verifyPlanningDevice` takes a complete connected snapshot and checks its
  registered types against the catalogue, then returns the matching shipped
  board on success. Discovery remains the source of registered types.
- `resolvePlanningAuxBoard` uses a separate identity for each node and
  distinguishes verified boards from declared boards whose HELLO data is
  unavailable. The caller must report the latter as unverified.
- `planningBoard` looks up a shipped board by its identifier for offline
  planning.
- `busLinkTransport` gives the link transport an auxiliary board needs on a bus
  type.
- `pinDrive` gives the drive levels a pin has, with their ratings or currents, and
  the one `auto` chooses there (`hwcaps::resolveDrive()`). `ratedBelowClock`
  tells whether a level is rated below the SPI clock its pin switches at.
  `PlanningPinNeed::drive_param_id`, `PlanningType::link_drives` and
  `clock_signal_id` name the settings and the bus's clock signal.

## Allocate a configuration

`allocateConfig(catalogue, desired, options)` in `drivelink/allocation.hpp`
plans hardware assignments without device I/O.

| | Offline | Online |
|---|---|---|
| Input | A main board | A complete snapshot; it checks the registry and uses the pending layout |
| UART pins reserved | The board's default link pins, unless `options.offline_link_pins` supplies another valid pair for that board | Those of the running and pending settings, only when the connected link uses UART (USB CDC links reserve none) |
| Closed pin groups on the main board | Every group stays closed | Those the device reports closed in GET_INFO (`DeviceInfo::closed_groups`); the others open |

- **Aux boards** keep every pin group closed. Pass the results of
  `resolvePlanningAuxBoard` keyed by node label. The SDK attaches an
  `AllocationDiagnosticSeverity::Warning` diagnostic when online allocation uses
  an unverified declaration.
- **Baseline.** Use `patch = true` to reserve unlisted entries. An offline patch
  needs a resolved full baseline. An offline full request uses an explicit
  baseline if supplied, otherwise the board's factory layout.
- **Inherited parameters.** Compatible entries inherit omitted parameters unless
  `reset_defaults = true` resets declared entries to their descriptor defaults.
- **`auto`.** Only `auto` on a catalogue pin, unit or frequency unit requests an
  assignment. Required pins and units need explicit values or `auto`. An
  optional pin may retain its unset value. An automatic LEDC timer resolves to
  `null` on a board with no such frequency unit.
- **Previous assignments.** An `auto` field keeps its baseline value when it
  can. Set `reassign = true` to place `auto` fields without that preference;
  fixed values still stay.

**Selected instances.** Set `target_instances` for a patch to exactly those
existing instances. They are planned together.

- This mode keeps fixed claims in the relevant resource domains and checks the
  selected instances' bus dependencies.
- Unset required pins on independent instances can remain unset. When such an
  instance has a fixed pin without its unit, or a fixed unit or LEDC timer
  without its pins, the solver reserves a fitting placeholder for the missing
  part. It does not write the placeholder. Planning fails if no placeholder
  fits.
- The CLI plans the full layout.

**Staging.** `knownPlanningAuxMismatches` identifies reported incompatibilities
for nodes whose bus and address still match the running connection.
`stageAllocation` rechecks a reviewed snapshot and sends pending parameter
batches in order, each at most `kMaxAllocationBatch` entries. The device checks
the layout after a whole batch, so instances in one batch can swap pins. Each
batch must leave a valid layout by itself: a failure keeps the earlier ones
staged, and the result says how many and why it stopped. It throws when the
first batch fails. The caller holds the configuration lease, reports uncertain
writes and reads back the pending layout. Save and reboot are separate actions.

**Results.** On success, `layouts.resolved` keeps the input shape with its
assignments filled in, and `layouts.effective` includes inherited entries for
full output. Use the existing configuration validation before applying either
form. Only complete validated layouts accompany results.

| Status | Meaning |
|---|---|
| `Optimal` | A validated layout with proven minimum cost |
| `Feasible` | A validated layout that may improve with a larger work budget (`Warning` diagnostic) |
| `Infeasible` | No layout satisfies the constraints. Inspect the `Error` diagnostics |
| `Exhausted` | The work budget ran out before finding a complete layout or disproving feasibility |

- **Diagnostics.** Input errors use `ConfigIssues`. Allocation diagnostics carry
  `severity` (`Error` entries precede `Warning` entries), the domain,
  configuration path, competing path when known, and hardware conflict when
  available. Failed or exhausted domains leave `domain` fields unassigned.
- **Work budget.** It counts deterministic operations across all domains, so the
  same input and limit produce the same result. Fixed domains with no `auto`
  fields run without spending budget (`work_limit = 0` validates fixed layouts).
  Automatic domains receive fair-share slices ordered from simpler domains (such
  as GPIO-matrix aux nodes) to harder ones, rolling unused budget forward into
  remaining domains.
- **Fixed alternate functions** (STM32). Up to a quarter of a domain's budget
  first places the instances one by one in several repeatable orders. The joint
  search then only accepts a layout that beats the best of those.

## Tests

The CTests `host-unit`, `host-concurrency`, `host-model`, `host-async`,
`host-link` and `host-config-apply` cover the library; see
[host/test](../test/README.md).
