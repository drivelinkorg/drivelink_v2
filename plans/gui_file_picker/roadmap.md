# GUI file picker — Roadmap

See [Design](design.md), [Decisions](decisions.md) and [Status](status.md).
The PR for each phase records verification and handoff. Sizes are changed
lines of code, tests and docs, excluding generated outputs.

## FP0 — Plan

**Scope:** Agree the design and create this folder, the root rules entry and
the generated decision index.

**Depends on:** none.

**Gate:** affected docs checks.

## FP1 — Shared embedded picker

**Scope:** Build the common shell host, QML surface and typed filesystem API
for open, save and directory selection. Prototype `QFileSystemModel` against
the design's responsiveness and error criteria before choosing the model.
Include Places, persistence, breadcrumbs, direct entry, sort/filter/search,
hidden files, suffix/overwrite preflight, folder creation, keyboard and
accessibility support, and drop-to-select. Add a gallery case and reusable
tests. Land the focus-scoped Escape contract with tests; keep production
callers on their existing dialogs in this phase.

**Size:** about 2,000–3,500 lines.

**Depends on:** FP0.

**Gate:** affected checks; gallery review in both themes, real Windows and
Linux desktop focus and scaling checks, and a large-directory and slow-storage
check. Simulate delayed/unavailable I/O in QtTest; also exercise mounted or
removable storage and UNC where available. Verify the window count, DISARM
reachability, focus restoration and that a late result cannot accept a
closed request. No `ci:full` or physical bench planned.

**Plan:** [phase-fp1.md](phase-fp1.md).

## FP2 — Tune and IMU

**Scope:** Migrate session open/save, both CSV command entry paths, and IMU
calibration import/export. Run blocking work off the GUI thread and preserve
the Tune recovery fence, requested run identity, IMU bounds and explicit
Apply. Use final-path overwrite confirmation for all saves. Update the
workflows' README contracts.

**Size:** about 1,000–2,000 lines.

**Depends on:** FP1.

**Gate:** affected checks; QtTest and vdev cases for all five pickers,
including armed operation, clicked DISARM during delayed I/O, Escape with
focus inside and outside, overwrite/cancel, adjacent workflow locks and
context changes. Verify that session open requires a fresh Run before
auto re-run and IMU import sends nothing. No `ci:full` or physical bench
planned.

**Plan:** [phase-fp2.md](phase-fp2.md).

## FP3 — Firmware and aux images, rollout

**Scope:** Migrate both image pickers including Choose another, unfinished
aux Continue and the existing image reviews. Keep inspection responsive
and retain both entry gates and the backend ARM inhibit. After all callers
have migrated, remove obsolete Qt Quick Dialogs imports and deployment
dependencies verified as unused. Update the GUI README, design rules and
agent-facing GUI guidelines. The operator guide is synchronized separately
through `/guide` on demand.

**Size:** about 750–1,500 lines, excluding generated notices.

**Depends on:** FP2 (FP1 is transitive; cleanup needs the last native
callers removed).

**Gate:** affected host and package jobs; vdev UI cases for open, replace,
cancel, stale context, blocked ARM, clickable DISARM and an active update
unaffected by Escape. Exercise the actual picker in a Windows installer
and Ubuntu package smoke check. No `ci:full` or physical bench planned
for the host-only scope.

**Plan:** [phase-fp3.md](phase-fp3.md).

**Notes from earlier phases:**
- FP2: use [`FileRequest`](../../host/gui/app/FileRequest.qml) for both image
  choosers. `Shell.qml` is itself the `host`; the aux target belongs in the
  `context` or the payload. `openFilePicker` refuses while `imagePickerOpen`, which
  still means a native dialog: redefine it as an active image request, keep
  `setImagePickerOpen` on from open to close, and drop the refusal.
- FP2: [`FileJobs`](../../host/gui/backend/file_jobs.hpp) runs a read off the GUI
  thread and returns the result there. `Connection` has one for panels
  (`panelFiles()`), which the image inspections can share. The result can arrive
  after the device armed, changed or left: check again on completion.
- FP2: `tests/test_support.hpp` has `shellPicker`, `pickFile` and `BlockedIo` (a
  hanging drive). `pickerBlocksArm` there opens a native dialog by name.
- FP2: `Shell.qml` holds the last `QtQuick.Dialogs` import. The dependency is in
  `tools/package_linux.py` (`QML_PACKAGES`), `tools/setup_linux.sh` and
  `host/gui/notices/notices.json` (Quick Dialogs 2, its two plugins and Labs
  FolderListModel). No QML file imports `QtCore` any more, so check
  `qml6-module-qtcore` and QmlCore as well.
- FP2: `host/gui/CLAUDE.md`, `host/gui/design.md` and the picker section of
  `host/gui/README.md` each still name the native image choosers.
