# FP2 — Tune and IMU

Move the five Tune and IMU calibration file workflows from the native
dialogs to the shared picker, and their file work to background threads.
The user was away for this phase and delegated its decisions to the agent
("you are allowed to make the decisions without asking me", 2026-12-26).
The choices are below; D-10 and D-11 extend the design.

## Steps

1. **File jobs.** `backend/file_jobs.hpp` runs one read or write per
   detached `QThread`, with copied inputs, and returns the result on the
   GUI thread. It refuses a path that another job still holds and more than
   four unfinished jobs. One atomic writer replaces the two copies in
   `tune_view.cpp` and `connection.cpp`; it compares the destination with
   what the picker showed the user right before the commit (D-10). Tests:
   `gui-file-picker` (`fileJobs`).
2. **Requests.** `app/FileRequest.qml` owns one caller's request: it opens
   the picker through an explicitly passed host (the shell), keeps the
   caller's payload, matches the request ID, and cancels when its context
   changes or it is destroyed. The shell passes the host to Tune, and to
   panels through Layout. The picker hands over the checked destination
   beside the URL. Tests: the workflow tests in steps 3 and 4.
3. **Tune.** Session save and open, recovery Restore and CSV export run as
   jobs. The page shows the running session operation with Stop waiting.
   Tests: `gui-tune` (`tuneSessionView`, `tuneFileJobs`, `tuneFilesInShell`).
4. **IMU calibration.** The generic bounded text-file calls become
   asynchronous, and the panel's import and export use the picker. Tests:
   `gui-panels` (`textFiles`, `calibrationPanel`, `calibrationFiles`).
5. **Docs.** The GUI README, GUI and design rules and the IMU panel README;
   notes for FP3 in the roadmap.

## Choices

- **Suffixes.** The Tune writers use the picker's `withSuffix` with one
  pair of constants per file kind, and the page gets its save options from
  the same constants. The calibration writer adds nothing: the picker
  applies `.json`, and the file is written at exactly the returned path.
- **Start folder.** The current session's folder for all three Tune
  requests, else the last accepted folder. Settings keys: `tune-session`
  (open and save), `tune-csv`, `imu-calibration` (import and export).
- **Session fence.** One save or open at a time. A save marks the session
  saved only if nothing changed since its snapshot, and the recovery file
  is removed only then, after any autosave in flight has landed. An open
  is refused if the session changed since the user chose Open, or if a run,
  a gain write or a lost connection blocks it when the file is ready. A save
  outlives a device change, but then only reports its result.
- **Recovery.** Restore uses the same background load. The immediate
  recovery writes on device change and close stay synchronous: they are the
  documented fence, and the file is in the local settings folder.
- **CSV.** The run is copied when the user accepts; the request carries the
  run number and the session it belongs to.
- **IMU.** Validating a calibration file (at most 64 KiB) stays on the GUI
  thread; only the read and the write are jobs. Read, Apply and a second
  file operation wait while a file is being read, so a review never changes
  under the user.
- **Closing the app** waits at most five seconds for Tune's writes in flight
  and as long for a panel's.
- **Not changed:** DISARM, Escape routing, the ARM inhibit, the wire, and the
  firmware and aux image pickers.

## Gate and exit

Affected host and GUI jobs on Windows and Linux. The roadmap's cases run in
`gui-tune` and `gui-panels` against vdev: armed operation, a clicked DISARM
while I/O is blocked, Escape with focus inside and outside the picker,
overwrite and cancel, the adjacent workflow locks, context changes, a fresh
Run after a session open, and an import that sends nothing. No `ci:full` and
no bench.

`TunePage.qml` and `CalibrationPanel.qml` no longer import
`QtQuick.Dialogs`. FP3 removes the last two callers and the dependency.

Estimated 1,200–2,000 changed lines; difficulty 7, importance 9.
