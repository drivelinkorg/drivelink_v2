# Host rules

Read the root rules, the [architecture overview](../docs/architecture.md)
for system boundaries, and [README.md](README.md) for builds and usage.

- The public `libdrivelink` API exposes typed C++ service results,
  descriptors, values and events.
- The CLI owns its readable, JSON/NDJSON and CSV output and its exit codes.
- Versions, compatibility and flashing belong in [host/update](update/README.md), never in the GUI, the CLI or the agent.

## Subsystem rules

When you edit shared tests in `host/test/` or change another subsystem's
integration with one of these components, read the rules for the behavior
being exercised.

| Rules | Cover |
|---|---|
| [libdrivelink](libdrivelink/CLAUDE.md) | Transport, session lifetime, service execution, model publication and OTA |
| [GUI](gui/CLAUDE.md) | Operator controls, GUI dispatch, command ownership and device workflows |
| [Agent](agent/CLAUDE.md) | Routing, leases, connection teardown and discovery |
| [ROS hardware plugin](ros/drivelink_hardware/CLAUDE.md) | Lifecycle, watchdog ownership and real-time callbacks |

## Shared contracts

- **Discovery.** Discover module types, values and actions from the device.
  Generated constants identify core and system IDs. Use the shared framing,
  Scanner and Reader/Writer.
- **Calls.** Serialize synchronous calls on a Client except emergency DISARM.
  Never make a synchronous call on the I/O thread.
- **Time.** Agent clients ping the agent and compose its ClockModel.
- **Uncertain outcomes.** Treat timed-out mutations and malformed mutation
  replies as uncertain. Automatically retry only eligible idempotent reads,
  with the documented exceptions: OTA WRITE for identical offset and data, and
  DISARM while it finds the serial rate.
  Reconcile uncertain OTA transitions through STATUS.
- **Commands.** Command producers supply finite holds. Flush queued values
  and pending TX generations before changing modes. Boot, clear and close
  invalidate traffic. Never replay values or arm automatically.
- **Dependencies** stay version/SHA256-pinned and vendored source untouched.

## Host tests

- Wait for device or GUI state and bound the wait only as a hang guard. Desktop
  scheduling can delay a tick, a request, or an event-loop callback. Check
  rates over measured intervals and wait for another thread's progress before
  acting on it.
- Retry a mutation in a test only when its explicit rejection guarantees no
  effect, such as Withdrawn or group-only StagingBusy. Keep assertions for
  expected refusals and report uncertain outcomes.
- For each hardware smoke check, follow its documented equipment and operator
  confirmation requirements. If either prerequisite is missing, record the
  check as pending in
  [plans/hardware-checks](../plans/hardware-checks/README.md).

## Tools

- **vdev** uses the actual core, command link (`Link`, `CoreLink`) and diagnostics (`diag.cpp`, `Reporter`), mock
  modules, the main targets' real modules on models of the board's hardware, and the
  firmware's real-time rules. A model refuses what the part refuses: each rule stands in `model_rules.hpp` with its source and
  has a test in `test_vdev_models.cpp` or `test_vdev_spi.cpp`. Use the firmware's own pure code instead of a copy. Don't add a dispatch, status, time or diagnostics encoder of its own: a scenario
  acts on frames or on the command task, and `older_core.*` only rewrites the current core's frames (distribution/D-53). Native
  storage defaults to in-memory. Keep the `-vdev` version marker after a
  simulated OTA so physical preflights refuse it.
- **CLI** `--json` stdout contains only envelopes/NDJSON; errors retain the
  exit code, device result and detail.

## Toolchains and CI

- Windows host binaries use Qt's MinGW kit exclusively. Firmware native tests
  use MSYS2 UCRT64 GCC 16.2; keep build dirs and runtime DLLs separate.
- CI includes Linux/MinGW unit and integration tests and installed-package
  smoke checks and must pass before a merge;
  [docs/development.md](../docs/development.md#checks-before-a-pr) lists what
  runs before a push and in CI.

## Distribution

- **Versions** come from the root `VERSION` through
  `cmake/DriveLinkVersion.cmake`, never a literal.
- **Notices.** Anything the installer bundles (a dependency, Qt module or
  plugin) needs a `gui/notices/notices.json` entry and its licence text;
  regenerate with `gen_notices.py --write`. Staging refuses an unlisted DLL.
  The CLI and agent notices are `host/notices/`, kept equal to the GUI's
  entries.
- **Licence files.** Every package ships the root `LICENSE` and `NOTICE` (as
  `LICENSE.txt` and `NOTICE.txt`) beside its third-party notices.
- **Installer.** Its AppId never changes. It never closes a program of DriveLink
  ([README](gui/installer/README.md)). Release installers come from CI's
  open-source Qt.
- **Linux `.deb` packages** (`drivelink-cli`, `drivelink-agent` and the GUI's
  `drivelink`) bundle no shared library; Qt comes from Ubuntu's packages. A
  new `import Qt…` in the GUI needs its `qml6-module-*` package in
  `tools/package_linux.py` Depends.
- **The agent package's maintainer scripts** never stop or restart the
  service on upgrade (stopping DISARMs every device; user decision
  2026-11-20). Only remove stops it; only a first install or a reinstall
  after remove starts it.
