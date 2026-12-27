# GUI file picker — Design

DriveLink will use one in-window picker for all file selection. It will
support a single open file, a save destination, or a directory, and a drop
can set the candidate without accepting it (D-1, D-3). Windows and Linux
are the release targets and use the existing Qt 6.10 API floor. The picker
accesses the GUI PC's filesystem, including OS-mounted network storage,
even when the GUI connects to a device through an agent. There is no
agent-side browser, multi-select, recursive search or file manager.

## Current workflows

Before this initiative all seven callers used a non-modal
`QtQuick.Dialogs.FileDialog`; FP2 and FP3 moved them to the shared picker.
[Qt 6.10 FileDialog](https://doc.qt.io/qt-6.10/qml-qtquick-dialogs-filedialog.html)
uses the native implementation where available (including Windows and
Linux with the GTK platform theme), with a Qt Quick fallback. Default
overwrite confirmation and folder creation come from that dialog.

| Caller and mode | Behavior to migrate |
|---|---|
| [Main firmware](../../host/gui/app/Shell.qml#L624) — Open | `*.bin` or All files; inspect with `inspectImage`, then show the existing review. Include Choose another. Keep capacity/board checks, install confirmation and OTA handling. |
| [Aux controller](../../host/gui/app/Shell.qml#L630) — Open | `*.bin` or All files; capture the aux target for `inspectAuxImage`. Include Choose another and Continue for a matching unfinished update. Preserve the image size/digest and version checks and the recovery restrictions. Selecting an image performs no update. |
| [Tune](../../host/gui/app/TunePage.qml#L68) — Open | `*.tune.json`, `*.json` or All files; preserve the warning before replacing unsaved runs, context and readiness checks, the recovery fence, and the explicit Run needed before auto re-run. |
| Tune — Save | `*.tune.json` or All files; preserve the suggested filename, session data, recovery handling and errors. The backend treats `.json` as sufficient and otherwise appends `.tune.json`, case-insensitively. |
| Tune — Export CSV | `*.csv` or All files; preserve the suggested filename and export of the requested run, from the newest-run action or a run's menu. The backend adds `.csv` if needed. |
| [IMU calibration](../../host/gui/modules/imu.i2c/CalibrationPanel.qml#L88) — Import | Calibration suffix or `*.json`, with All files. Keep the bounded UTF-8 read, content validation, provenance and review. Import alone sends nothing; Apply is separate. |
| [IMU calibration](../../host/gui/modules/imu.i2c/CalibrationPanel.qml#L158) — Export | Calibration suffix or All files; preserve the suggested name, `.json` default suffix, last-read provenance, export note and atomic write. |

Sources: [Tune file flows](../../host/gui/backend/tune_view.cpp#L1250),
[Tune path normalization](../../host/gui/backend/tune_session.cpp#L488),
[panel text-file operations](../../host/gui/backend/connection.cpp#L1109),
[main image inspection](../../host/gui/backend/connection_ota.cpp#L64)
and [aux image inspection](../../host/gui/backend/connection_aux_update.cpp#L74).
Directory selection adds a generic mode with no production caller.

## Component and request contract

- `Shell.qml` hosts one picker above its body scrim and below the status bar.
  The picker uses DriveLink style controls. A typed C++ GUI backend owns
  filesystem work, directory model roles and file/URL conversion. Keep the
  picker independent of `Connection`, Tune and modules. Pass the request
  interface explicitly to the callers, including to dynamically loaded
  panels through Layout; avoid an app-wide QML singleton with caller state
  or a module importing the shell.
- A request specifies mode, title and optional action label, filter labels
  and patterns, optional initial folder and suggested leaf name, save
  suffix policy, and a stable settings key. It returns one absolute local
  file URL or one cancellation. The caller retains its own action and
  validation. The shell separately knows whether the caller is an image
  chooser; generic picker options cannot suppress ARM or DISARM.
- One request is active at a time. Capture the requesting context and
  trigger, including the run or panel target where relevant. Cancel when
  the context goes away or a higher-priority shell state (such as link loss,
  disconnect or reboot) takes over. Fence both picker replies and caller
  completions by request and owner identity. A completed write may remain
  on disk after its caller goes away; its result must never update a new
  session or instance. Recheck workflow restrictions before applying a
  result. Update reviews and IMU Apply keep their explicit confirmations.

## Presentation and interaction

- Use a centered, width- and height-bounded surface in the shell body,
  with the existing scrim, raised surface, border and dialog shadow.
  Follow [GUI design rules](../../host/gui/design.md#visual-language):
  Inter, DriveLink theme tokens, compact rows, bundled Lucide icons, and
  visible focus. Check both themes at 2560×1440 and 1920×1080 and also
  at the effective minimum window size and a non-default display scale.
  Collapse Places into a reachable control when width is limited. Keep
  the path, filename, inline status and actions usable while the list scrolls.
- Browse via Places, parent/back/forward, clickable breadcrumbs and an
  editable path with a keyboard shortcut (e.g. Ctrl+L). Folder activation
  navigates. Enter or double-click on a file row only selects it; the
  focused Open or Save action accepts it. The directory mode has an
  explicit Select Folder action (D-9).
  Direct input and a single file or directory dropped on the picker set
  a candidate or navigate as appropriate; they never accept automatically.
  Reject unsupported URLs, multiple drops and wrong item types clearly.
  Drop is accepted only inside the open picker; it does not copy or move files.
- Keyboard support includes Tab/Shift+Tab, arrow keys, Home/End, Enter
  to activate or accept as indicated by focus, and an explicit Cancel
  control. Give icon-only controls accessible names; expose row names,
  item type, selection and validation state. Keep DISARM reachable by
  pointer and keyboard focus. On close, restore focus to a live, enabled
  launcher or a safe fallback; never restore it to a stale editor. Render
  path and file-derived strings as plain text.

## Safety and lifetime

The [GUI rules](../../host/gui/CLAUDE.md#disarm-and-dialogs) distinguish
image pickers from Tune and panel pickers. Currently `Shell.qml` binds
image-picker visibility to `setImagePickerOpen`, and
[`LocalConnection::armEnabled`](../../host/gui/backend/connection.cpp#L216)
enforces the inhibit. Keep it active from opening an image request until
it actually closes, with no gap during picker substeps. Preserve disarmed
entry requirements for initial selection and replacement. The status bar
is outside the page scrim; the picker must never use a Qt modal popup,
a separate window or a safety route owned by a page.

[`SafetyKeys`](../../host/gui/backend/safety_keys.cpp) handles Escape in an
application event filter. A QML `Keys` handler alone cannot implement D-2.
Scope cancellation to the active picker's focused surface and its own
child controls, including during validation and overwrite review. One
physical Escape cancels one step without falling through to DISARM or to
the underlying update review. Outside that focus scope, the existing
Escape, edit cancellation, auto-repeat and window-drag rules still apply.
The red button must invoke the existing DISARM path directly, including
for remote observers. Show and announce Escape as Cancel while focus is
in the picker; the status bar must not advertise it as DISARM in that
state. A covered page cannot receive pointer or action shortcuts such as
Tune F5. Preserve the ability to open Tune and IMU pickers while armed.
Cancellation or a drop must never send a device command, arm the device,
install an image or apply calibration.

## Filesystem behavior and save validation

- Places use platform standard paths (Home, Documents, Downloads where
  available) and visible roots. Use Qt's
  [QStandardPaths](https://doc.qt.io/qt-6.10/qstandardpaths.html)
  and [QStorageInfo](https://doc.qt.io/qt-6.10/qstorageinfo.html) rather
  than hard-coded home or mount directories. Provide Windows drive roots
  and direct UNC entry, and Linux `/` and visible mounts. Support Unicode
  paths, spaces, OS separators, case rules, symlinks and broken links.
  Round-trip paths with [QUrl local-file APIs](https://doc.qt.io/qt-6.10/qurl.html),
  avoiding URL concatenation and operations that change path meaning.
- Show directories ahead of files; offer name, size and modified-time
  sorting, caller-provided name filters with All files, current-directory
  name search and a hidden-files toggle. Filters do not hide navigable
  folders. Use the existing app settings path (including `--settings`
  isolation and screenshot persistence rules). Save the accepted folder
  only; canceled and stale requests do not persist paths. Start from the
  current Tune session's folder when available, then the last accepted
  folder for the workflow, then Documents or Home.
- Use a virtualized list with generic bundled icons and cached row data.
  List only the current directory and avoid probing other volumes or
  resolving metadata inside delegates or bindings. Preserve loading,
  empty, inaccessible and disconnected states, and allow fallback,
  refresh or cancellation while a request is slow. Prototype
  [QFileSystemModel](https://doc.qt.io/qt-6.10/qfilesystemmodel.html)
  first: Qt documents threaded population, but FP1 must also exercise
  model entry points, volume discovery, path probes and errors on slow
  paths. If a worker-backed directory model is needed, use bounded
  background work and discard stale replies rather than waiting for a
  blocked OS call on the GUI thread.
- Open validates a readable existing regular file. Select Directory
  returns a usable existing directory. Save validates the proposed name
  and parent, supports explicit folder creation, and computes the **final
  destination** before checking for overwrite. Share each caller's
  suffix rules with the actual writer. Confirm the specific path inline
  through an explicit Replace action; editing the path or detecting a
  change before writing invalidates the confirmation. Never treat a
  metadata check as proof that I/O will succeed. Keep the existing atomic
  writers and report actual failures; the preflight is not an atomic
  compare-and-replace against other processes.
- Move slow reads, writes and content processing off the UI thread in
  FP2/FP3 (D-8). Copy only the inputs needed for the work, keep bounds and
  content checks, publish current results on the GUI thread, and preserve
  Tune's save/autosave ordering. No background picker job issues device
  commands. Stalled filesystem work must not prevent DISARM or cancel.
