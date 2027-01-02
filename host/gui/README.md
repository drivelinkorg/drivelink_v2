# DriveLink desktop GUI

The Qt Quick operator application, over
[libdrivelink](../libdrivelink/README.md), for direct serial/TCP and remote agent
connections. See [host build](../README.md#build) to build it and the
[operator guide](https://drivelinkorg.github.io/drivelink_v2/) for operator
workflows.

| Read | For |
|---|---|
| [GUI rules](CLAUDE.md) | ARM and DISARM authorization, lease handling and loss, holds, callback lifetime, configuration writes and theme constraints. Read them before changing motion controls |
| [Design rules](design.md) | What the screens show and why |
| [Figma guide](design-figma.md) | File keys, component IDs, how to find a screen and the editing traps. Start Figma work there |
| [Library API](../libdrivelink/README.md), [protocol specifications](../../docs/protocol/) | Device requests and delivery semantics; message details and recovery |

## Source map

| Area | QML entry | C++ owner | CTest |
|---|---|---|---|
| Shell, direct connection, Device and faults | [Shell](app/Shell.qml), [Connect](app/ConnectPage.qml), [Device](app/DevicePage.qml), [device settings card](app/DeviceSettingsCard.qml), [faults drawer](app/FaultsDrawer.qml), [popover](app/Popover.qml), [callout](app/Callout.qml) | [Connection](backend/connection.cpp), its [opening](backend/connection_open.cpp), [end and reconnect](backend/connection_close.cpp) and [loop statistics](backend/connection_loop_stats.cpp), [device models](backend/device_models.cpp), [safety keys](backend/safety_keys.cpp) | `gui-backend` |
| Command line and screenshot mode | — | [Options](app/options.cpp) and their refusals, [screenshot stages](app/screenshots.cpp), those of the [updates](app/screenshots_update.cpp) and of [Monitor and Tune](app/screenshots_live.cpp) | `gui-options`, `gui-screenshots` |
| Window frame and title bar | [Status bar](style/DLStatusBar.qml), [window buttons](style/DLWindowControls.qml), [edges without a system frame](app/WindowEdges.qml) | [Window frame](app/window_frame.cpp) | `gui-quick`, `gui-settings` |
| Agent connection and lease | [Agent tab](app/AgentTab.qml), [remote cards](app/RemoteCards.qml), [lease dialogs](app/LeaseDialogs.qml) | [Remote connection](backend/connection_remote.cpp), [remote state](backend/remote_model.cpp) | `gui-remote` |
| Keep or go back from a main update | [Device](app/DevicePage.qml) | [OTA connection](backend/connection_ota.cpp), [OTA model](backend/ota_model.cpp) | `gui-backend` |
| Firmware page | [Page](app/FirmwarePage.qml), [dialog](app/FirmwareDialog.qml) on the [shared update dialog](app/UpdateDialog.qml) | [Model](backend/firmware_updater.cpp) over [host/update](../update/README.md), [its texts](backend/firmware_view.cpp), [the link it borrows](backend/connection_handover.cpp) | `gui-firmware`, `gui-remote` |
| Restoring a backup | The Firmware page, [dialog](app/RestoreDialog.qml) | [Model](backend/config_restore.cpp) over the library's [configuration files](../libdrivelink/README.md) | `gui-restore` |
| Aux controllers | [Aux page](app/AuxControllersPage.qml) | [Aux page connection](backend/connection_aux_page.cpp), [aux status model](backend/aux_status_model.cpp) | `gui-aux-page` |
| Unfinished aux updates | The Aux page | [Aux update connection](backend/connection_aux_update.cpp), [aux update model](backend/aux_update_model.cpp) | `gui-aux-update` |
| Layout, live values and actions | [Layout](app/LayoutPage.qml), [layout dialogs](app/LayoutDialogs.qml), [param row](app/ParamRow.qml), [action row](app/ActionRow.qml) | [Layout operations](backend/connection_layout.cpp), [live operations](backend/connection_live.cpp) | `gui-backend`, QML layout tests |
| Drive settings | [Param row](style/DLParamRow.qml) | [Drive model](backend/drive_model.cpp) | `gui-drive` |
| Pin and unit planning | [Hardware dialog](app/LayoutHardwareDialog.qml) | [Planning operations](backend/connection_hardware.cpp), [planning model](backend/layout_hardware.cpp) | `gui-backend` |
| Monitoring and manual command | [Monitor](app/MonitorPage.qml), [command control](style/DLCommandControl.qml), [plot area](app/PlotArea.qml) | [Monitor connection](backend/connection_monitor.cpp), [command planning](backend/command_model.cpp), [plot rendering](app/plot_item.cpp) | `gui-monitor` |
| Tune and plant identification | [Tune](app/TunePage.qml), [identification cards](app/IdentifyCards.qml), [plot legend](app/PlotLegend.qml), [time axis](app/PlotTimeAxis.qml), [cut markers](app/PlotCutMarkers.qml) | [Tune operations](backend/connection_tune.cpp), [session codec](backend/tune_session.cpp), [session and file work](backend/tune_view.cpp), [identification](backend/identify_model.cpp) | `gui-tune` |
| Module panels | Layout panel tab | [Panel registration](modules/register.cpp), [IMU panels](modules/imu.i2c/README.md) | `gui-panels` |
| Embedded file picker | [Picker surface](app/FilePickerSurface.qml), [a caller's request](app/FileRequest.qml) and [shell](app/Shell.qml) | [Requests and model](backend/file_picker.hpp), [filesystem operations](backend/picker_filesystem.hpp), [background reads and writes](backend/file_jobs.hpp) | `gui-file-picker`, `gui-picker-gallery` |
| Settings and components | [Settings](app/SettingsPage.qml), [gallery](gallery/Gallery.qml) | [Settings storage](backend/app_settings.cpp), [style registration](style/style.cpp) | `gui-settings`, `gui-gallery`, QML component tests (`gui-quick`) |
| Updates of DriveLink itself | [Card](app/UpdateCard.qml), and the mark, the toast and the restart in the [shell](app/Shell.qml) | [Updater](backend/app_updater.cpp) over [host/update](../update/README.md), [settings file across versions](backend/settings_file.cpp) | `gui-app-update` |
| Shared model and test code | — | [List-model bases](backend/rows.hpp), [snapshot lookups](backend/snapshot_util.hpp), [subscription-slot rules](backend/connection_internal.hpp) | [Test helpers](tests/test_support.hpp) for every C++ GUI test, [simulated aux](tests/aux_fixture.hpp) for the aux ones |

## Embedded file picker

A workflow declares a [`FileRequest`](app/FileRequest.qml) with the shell as its
`host` and the session or instance the file is for as its `context`.
`open(options, launcher, payload)` shows the picker; `chosen(file, payload,
target)` follows only for an accepted file, and a changed context cancels the
request. Tune, and Layout for its module panels, get the shell as `pickerHost`.

Underneath, `Shell.openFilePicker(options, owner, launcher)` returns a request ID, or zero
if it couldn't open the picker. Pass a live `owner`, a focusable `launcher`
(or null), and `filePickerOptions` with the mode, title, optional action
label, filters (`label` and `patterns`), initial folder URL, suggested name,
save suffix policy and stable settings key. Connect to `fileSelection.finished`
and match the ID and the requesting context before consuming the result.
An empty URL means cancellation. An accepted URL is absolute on the GUI PC.
There is no device action or content I/O in the picker.

Open, Save and Select Folder share one in-window surface. Activating a file row
or dropping a file only sets the candidate; the primary action accepts it
(gui_file_picker/D-9).
Places and filesystem probes run on bounded workers. Obsolete jobs cannot
publish or persist paths. An accepted folder is remembered per settings key
in the app's INI file (`--settings` isolates it; screenshot mode doesn't
persist). Save applies the suffix before confirming Replace and checks the
destination again after confirmation. Preflight is advisory; callers own
their writes and share their suffix rules with the picker.

Callers read and write through [`FileJobs`](backend/file_jobs.hpp), one
background thread per file. It refuses a path that an unfinished job still
holds. `writeAtomically` compares the destination with the checked one
(`target`) right before the rename and leaves a file alone that appeared or
changed since (gui_file_picker/D-10). Closing the app
waits at most five seconds for each owner's writes.

The shell scrim blocks the page and its shortcuts below the status bar.
`SafetyKeys` consumes a physical Escape only when its active focus item is
inside the picker; Escape elsewhere still takes the ordinary shell route.
The red DISARM control stays reachable.

**Firmware files and backups** are chosen only while disarmed (gui_file_picker/D-12). ARM is off from the request
until the picker closes. A cancelled picker leaves everything as it was. An accepted file is read and checked in a
background job for the device it was chosen for; when another device is connected by then, it is not kept
(gui_file_picker/D-13). Choosing a file installs or restores nothing: that takes the page's own button and dialog.

Run `drivelink-style-gallery --picker` to exercise all three modes, or add
`--size 1920x1080 --out shots/` to render light and dark PNGs without a display.

## Window frame

The status bar is the title bar ([design](design.md#shell-and-safety)).

- **Windows.** `WindowFrame` keeps the normal window style and only gives the
  caption's area to the page, so Snap, the resize borders, the shadow and the
  animations stay the system's. It reports the maximize button as part of the
  frame, which Windows 11 needs for the Snap layouts menu; the button's hover
  and press then come from `WindowFrame`.
- **Linux, and the offscreen platform.** The window is frameless, and
  `WindowEdges` draws its border and resize edges. The system still does the
  moving and resizing.
- On a screen without 1920 × 1080 free beside the taskbar, after scaling, the
  window starts maximized, so its buttons and DISARM are on the screen. On one
  too small for the minimum size, that size shrinks to the screen.
- On Linux the window manager takes Esc during a drag, so it cancels the drag and
  sends no DISARM. Windows takes it too, but there `WindowFrame` sends the DISARM.
- The tests run offscreen, so they don't cover the Windows part. After a change
  to `window_frame.cpp`, try Snap, the resize edges, dragging and the three
  buttons in the real window, at 100 % and at another display scale.

## Monitor link budget

Monitor estimates incoming serial load ([budget model](backend/monitor_model.cpp),
[streams and capture](../../docs/protocol/core.md)).

- **Baseline.** 921600 baud 8N1, or 92,160 bytes per second.
- **Cost.** A subscription with `k` values costs `9 + 12 + 4*k` bytes per frame.
  The estimate includes the status stream and active subscription groups at
  their stream rates.
- **Rate.** The firmware link task sends each group's latest sample at most once
  per millisecond, so Monitor caps a group's rate at 1 kHz.
- **Refusal.** Monitor refuses plot additions that would exceed the budget. Use
  on-device capture for higher-rate recording.

## Disconnect

- Disconnect (above Firmware and Settings in the connected rail) returns to Connect after
  teardown. Closing the window uses the same warnings and quits after teardown.
  One Cancel/Disconnect or Cancel/Quit dialog lists every applicable warning.
- `controllingMotion` covers this GUI's ARM in flight or active control. A
  remote observer can leave while the lease holder keeps driving. Unsaved
  configuration stays on the device until it reboots.
- The status bar shows Disconnecting… during teardown and keeps DISARM available
  while there is a link. Disconnect and window close wait for
  [plant identification](#plant-identification) to write the mode back.

## Firmware page

It lists the versions of a channel and installs one on the main controller and its auxes. `host/update` decides what fits, downloads and
installs; [`FirmwareUpdater`](backend/firmware_updater.hpp) runs it on a job thread. It is the only way in the GUI to install firmware: the Device
and Aux pages lead here.

- **Without a device** the page lists the versions and their changes. With one, every version gets its verdict, and the selected one its steps.
- **The list** is loaded when the page opens and the last answer is over an hour old, and by Refresh. Never in a render run. Without a
  network the last good list stays, with its date, and the next opening asks again.
- **The channel** starts as in Settings (`updateChannel()`). The page's own tabs aren't stored (distribution/D-DU9a-4).
- **Reading the device** needs it disarmed: an aux's version is a signal, so `readDevice()` borrows a subscription group for a moment. It runs in
  one job of the session's service executor, where it can't meet a group change of this window. It is read again when the page opens, after
  a restart and after an installation.
- **In a latched fault** the page installs all the same, and the plan carries a note about it (distribution/D-DU9c-1). Never while armed.
- **The tab Files** installs files of this computer, one row per controller, each a package (`.zip`) or a single image (`.bin`). The main or an
  aux can be updated alone. Install needs the checkbox that the user trusts the source, which a changed choice of files takes back, as it does the choice to update the main alone. The rows
  belong to the connected device and go with it. Only the CLI installs an aux image of another version than its main
  (`aux-update`) or leaves a main unconfirmed (`ota-upload --no-confirm`) (distribution/D-DU9c-5).
- **An installation** downloads first, while the window is still connected and nothing arms. Then the window gives its link away:

| State (`HandOver`) | What holds |
|---|---|
| `Preparing` | Connected. ARM, configuration changes and other updates are blocked with the reason. DISARM works |
| `Leaving` | `handOver()` checked arm state, lease and updates again and closes the connection |
| `Gone` | `handedOver()` was emitted. Nothing in this window opens a link; `handOverLink()` has the endpoint, the rate and the agent's Hello |
| `None` | `takeBack(true)` reopens the link for as long as a reboot may take, also after a failure. Then Retry is the user's |

- **A device of an older version** has no connection in this window. The mismatch card leads to the page (`mismatch().updatable`), which reads it
  and installs in update mode. There is no backup, and its auxes show only afterwards. This doesn't work through an agent.
- **A confirmation that was held back,** because the configuration was lost in the update: the dialog, and a note on the page after it is closed,
  offer Keep and Go back while the device is connected. After Keep a button opens Auto-assign all in Layout.
- **Restoring a backup** has a card of its own. `ConfigRestore` reads the file in a job, compares it with the device and shows the
  differences; only Restore and save writes. It needs a disarmed device without a latched fault, unsaved changes or an update, and says
  which of them is in the way. The dialog follows the device: a change meanwhile shows the new differences, and a restart or a lost link ends it. The backup of another device needs a checkbox more (distribution/D-DU9c-3). Values that the file doesn't name go back to their defaults, and the
  device isn't restarted by itself. Disconnect and closing the window wait until it has ended. After a lost reply nothing is sent again: choosing the file once more shows what still differs.
- **The Device page** shows the installation as its last update, and drops the unsaved changes that the restart lost.
- **The window** doesn't close during an installation, and DriveLink itself isn't updated.
- **An agent of another version** refuses the connection. The Agent tab shows what to do, with a copy button for the command on the robot.

`DRIVELINK_TEST_SHOTS=<folder>` makes `gui_firmware_tests` and `gui_restore_tests` keep a picture of each state, dark and light.

## Updates of DriveLink itself

`host/update` finds, downloads and installs; `AppUpdater` runs it on a job thread and remembers the user's choices.

- **When it checks:** at the start of a window and once a day. Never by itself in a development build, and never in a render run. A check that
  failed is made up for within an hour, and the last good list stays in use.
- **What it tells:** a dot on Settings, and one toast per version, which waits while the device is armed or arming. A version that the user
  skipped or went back from isn't offered by itself again; Check now shows it.
- **Installing:** refused while a device is armed, while an update of a controller runs and, on Windows, while another DriveLink window is open. The
  shell disconnects first (with the warnings of Disconnect), because the system can ask for an administrator for any time.
  - **Windows:** the app closes only when the setup runs; if it doesn't, Settings says why and nothing has changed.
  - **Ubuntu:** the window stays until the [packages are installed](../update/README.md#on-ubuntu), and then `main()` starts it again with the same
    options. Other windows go on with the version they have. If the agent on this PC still runs the version before, the next start says how to restart it.
- **apt's channel** (Ubuntu): the card shows it, and can set it to the chosen channel without installing anything. The question before an
  installation says which one it will be.
- **Every window holds `AppWindowMark`,** also one without a device: no setup replaces the files under it.
- **The next start** says once what the update did.

**The settings file** has a format number (`file/format`) and the version that last opened it. The first start of another version keeps one
copy beside it (`.before`), without the agent tokens. A version that meets a newer format uses the copy, if it can read it. Raise
`kSettingsFormat` when an older version would misread what the new one writes (distribution/D-DU10a-7). `prepareSettings()` must run before
anything reads the file.

`DRIVELINK_TEST_SHOTS=<folder>` makes `gui_app_update_tests` keep a picture of each state of the card, dark and light.

## Device settings

The Device page's Device settings card edits the system params. The page's
System diagnostics card reads task stack marks, loop placement and the last
captured crash over the DriveLink connection.

**Rows**

- They are every `Param` item of the system type that is not ReadOnly and has a
  value, from the descriptors in the snapshot (`ParamTable::resetSystem`;
  nothing is hard-coded): ungrouped names first, then a heading per name prefix.
- The card starts closed and keeps its state while the app runs. Closing it takes
  the focus, so an open edit is sent as on any focus loss; `deviceSettings`
  counts the refused ones (`refused`) for the closed card's badge.
- `ParamTable::columnBreak` splits the open card into two columns of whole groups.
- The card has no Save or Discard: the status bar, the banner, the Configuration
  card and the Discard dialog own them.
- Rows reuse Layout's field, parser, range and note code (`DLParamRow`,
  `setParamText`, `sendParam`): each SET is sent once, then read back; Esc and
  DISARM cancel an open edit unsent. Cancel in "Apply live edit?" puts the
  device's value back in the field.
- Live rows (`status.rate_hz`, `diag.*`, `watchdog_ms` while disarmed) apply at
  once and show Unsaved until SAVE or REVERT.
- Reboot rows (`limits.*`) stage a value and show
  "Current 4 → Pending 6 · after reboot". A system param is never staged by
  being "not configured": only its reboot flag stages it, and its subject is
  `system.<name>`.

**Locks** follow one rule with Layout (`rebootBlocked()`, `liveParamBlocked()`).

- Armed locks `watchdog_ms` and every reboot row.
- An observer of another client's lease cannot stage a reboot row (row note
  "Needs the control lease", tooltip with the holder), while its live rows wait
  for the Confirm live edit dialog.

**Limits.** Layout counts use the pending limits (`pending_system_params`, the
running ones when absent), because the device checks layout ops against those. A
limit SET below what the pending layout uses is refused with Capacity
("The pending layout uses more than this").

**Safe mode** runs reboot rows at their defaults while GET_PENDING keeps the
saved values, and that difference alone does not set the device's reboot flag.

- Such a row is not pending: it shows the saved value with the neutral note
  "Safe mode runs 4 · 6 after a normal boot", and the "N pending" badge leaves
  it out.
- `pendingChanges(snapshot, safeMode, pendingReboot)` lists system differences
  only once the device reports a pending reboot. The rows are then violet, and
  both keep the same label, because it cannot tell saved from staged per row.

**SAVE then DISCARD** leaves the device's reboot flag set with nothing different
in GET_PENDING.

- The connection remembers that a SAVE was seen while a reboot was pending
  (reboot flag set, nothing unsaved), because a later staged and discarded edit
  leaves the unsaved flag set. `deviceSettings` carries both flags.
- `savedThenDiscarded`: card note and banner "Saved settings are waiting for a
  reboot." with Reboot. Save and reboot stays available and keeps the values
  shown.
- `discardAfterSave`: extra Discard dialog text, that the next boot still loads
  what was saved.

### Serial link settings

These are `link.baud`, `link.tx_pin`, `link.rx_pin` and `link.transport`
([contract](../../docs/protocol/core.md#link-settings-and-trial)).

- **Connect** defaults to `Auto` baud (`kBaudAuto`, 0) alongside the 8 fixed
  firmware rates (`115200`–`3000000`). Recent serial entries connect with `Auto`
  using the last known rate as the hint.
- **Before the reboot.** Staging a `link.*` change shows an inline warning note
  in the card and opens a non-modal link-reboot dialog (DISARM stays live)
  before Save and reboot / Reboot. It states the 30 s (baud) or 120 s (pin, with
  wire-move prompt) trial window.
- **After the reboot** the reconnect overlay shows a live countdown (and a
  move-wires callout on a pin change), auto-detects and settles via
  `settleLinkTrial`. It reports `Confirmed`, `Reverted`, `Deferred`,
  `WrongDevice`, `OtherLink`, or the `Not reachable` recovery overlay with Reset
  + `esptool` NVS-erase hint and `Retry (Auto baud)`.
- **Connecting to a device already in a trial** shows the
  **Serial link on trial** banner with countdown and **Confirm link** (blocked
  with holder name for a remote observer without the lease) and pauses ARM, OTA
  and `link.*` edits.
- **Transport** (multi_controller/D-169). The link rows show on any board that
  offers a UART link (`hwcaps::offersUartLink`, or the running link for an
  unknown board), over USB too. A staged change of transport says to confirm
  from a host on the new transport within 120 s. After the reboot the GUI waits
  only the normal reconnect window on the old endpoint, then shows the link-lost
  overlay naming the new link. Connecting on the new port shows the trial banner
  and **Confirm link**.
- **Pin reservations** (`uartLinkPins`) follow each link set's transport: a USB
  link's PD8/PD9 stay module pins.

### Device settings tests

| Where | Tests |
|---|---|
| `gui-backend` | `deviceSettingsLogic`, `deviceSettingsOperations`, `deviceSettingsInSafeMode`, `deviceSettingsInShell`, `linkTrialUiLocal`, `linkTrialPty` (Linux PTY) |
| `gui-remote` (Linux) | `deviceSettingsThroughAgent`, `linkTrialThroughAgent` |
| QML layout tests | The row notes |
| Screenshots | The `device-settings` scenario |

## Aux controllers

The Aux page is shown while the running or the pending layout has an aux node: a
type with a bus attachment in the [planning catalogue](../data/planning.json).
Its selection is its own: Layout keeps its node, param filter and custom panel.

- **Status** is the selected node's
  [link.aux](../../docs/protocol/types/link.aux.md) signals, live through the
  one subscription group Layout uses. What the aux tells in its HELLO is empty
  before the first one, and every value is empty without a fresh sample.
- **Settings** are Layout's rows for the same node, under the same locks, staging
  and lease rules.
- **Board.** The board chosen here gives the channels their pin and unit choices
  in Layout. It is this window's declaration: nothing is sent, and it ends with a
  reboot or the connection. **Use reported board** is offered when the ID and the
  table hash the aux reports match a board that fits its bus.
- **Drive levels.** The link pins of the aux itself are rows here:
  `miso.drive` on an SPI bus, `sda.drive` and `scl.drive` on I2C
  ([drive levels](#drive-levels)). While the device warns `DriveNotApplied`, the
  page says that the aux runs those pins at their default.
- **Channels** are the instances wired to the node in either layout. Each opens
  in Layout, whose **Choose board…** leads back.
- **A staged aux** has settings, a board and channels, but no status and no update
  until the reboot.

## Aux controller updates

The [Firmware page](#firmware-page) installs them. The Aux page shows the state of the device's aux update
([aux-update.md](../../docs/protocol/aux-update.md)) and deals with one that was cut off.

- **STATUS** is read once per connection and boot, and
  every 2 s while the page is shown, the state is unknown or an update that this
  window doesn't run is active. After an ABORT it is read every 200 ms until the
  device lets go. A failed read keeps an active update's block; with no state
  read at all, reboots stay blocked.
- **An active update**, whoever runs it, blocks ARM, configuration changes,
  reboots and the main controller's update, each with the reason.
- **An unfinished update** is offered as Abort, with the way to the Firmware page, which
  installs the firmware again (distribution/D-DU9c-4). Nothing aborts it by itself.
- **A ROM recovery** (`aux-recover` in the CLI) blocks the same way, and the page names it as a recovery.
- **An interrupted link** aborts nothing: after the reconnect the page shows the
  unfinished update.

## Layout: pins and peripheral units

- **Pickers.** Select an instance in Layout. The pin and unit pickers use the
  connected board's capabilities, including alternate functions and reserved
  pins.
- **Aux nodes.** Choose the aux's board on the [Aux page](#aux-controllers) to see
  its choices. The declaration carries an unverified warning. It ends when the device reboots or
  the connection closes, and when the node is removed or rewired to a bus that
  does not accept that board. A known mismatch blocks planning for that node.
- **Auto-assign.** Choose **Auto-assign…**, select the fields to assign, and
  choose **Review assignment**. The planner uses the pending layout and keeps
  fixed assignments. An unfinished instance elsewhere can stay as it is when its
  claims can be accounted for.
- **Auto-assign all.** **Auto-assign all…** above the instance tree plans the
  selected instances together, on the main board and every aux with a declared
  board. One by one, an early instance can take the pins or timers a later one
  needs.
  - It fills unset required pins (with the chip selects that aux nodes use) and
    their units. It keeps what is set, and leaves optional pins unset; assign
    those on the instance.
  - **Reassign** also replaces the set pins and units of the selected instances.
    Instances with nothing unset must be selected by hand, and the review says
    how many set pins move.
  - An instance that can't be planned is listed with the reason and skipped: no
    board chosen for its aux, a known mismatch, or an SPI bus whose aux nodes
    share a number or have one without a chip select. A blocked bus also blocks
    the instances behind it that need its missing pins.
  - The changes go to the device in one batch. Above 64 values, each board gets
    its own, the main board first; a refusal then keeps the boards already
    staged and says how many assignments that is.
- **Stage.** Inspect the proposed changes and warnings, then choose
  **Stage changes**. If the pending values change during review, run the planner
  again. The existing Save and reboot action writes and activates the pending
  layout.
- **Catalogue.** The GUI bundles the generated allocation catalogue as a Qt
  resource.

### Drive levels

The setting of an output pin's drive stands beside its pin, in one row that
counts and is filtered as one. It is live, and locked while armed.

- **Choices** show what a level means on that pin: its rated frequency, or its
  current on a chip without ratings. They are the levels that both the running
  and the pending pin have, because the device accepts no other.
- **The note** describes the pin the row shows, and what `auto` chooses for it.
  The choice comes from `hwcaps::resolveDrive()`, as in the firmware.
- **The clock** is the one the SPI bus reports (the catalogue's `clock`). The live
  group samples it with the node shown, and the value holds until the next boot,
  the disconnect, or its bus leaving the layout. Without one the note says so.
- **The warning** shows when the chosen level is rated below that clock. Only the
  pins that switch with it get one: SCLK, MOSI and CS, and an aux's MISO.
- **Aux pins** need the aux's board for all of this; until it is chosen the
  choices are the plain level names. The same holds, with its own note, while the
  aux reports another board than it should have; the main's pins on its bus and
  its `nrst` keep their description. Changing an aux's level restarts its link,
  which the page says above the rows.
- **A removed instance** keeps its rows, read-only and without notes, until the
  reboot.
- **On a device the catalogue doesn't match** each setting is a plain row.

### Rendering the review

Use `scenarios.py --only layout-auto-assign` (or `layout-assign-all` and
`layout-assign-all-review`) to render the dialogs with a simulated aux board in
both themes.

## Tune

- **Controllers.** Discover running controllers with a testgen-capable f32
  input. The gain editor uses live descriptors flagged `tune`.
- **Gain writes.** Gain drags coalesce to at most one send per 50 ms with a final
  send on release, and only one write per gain is in flight. Saved gain values
  are known only after a clean configuration read. Revert waits for pending
  writes and sends one live batch.
- **Run.** It requires this window's accepted ARM and ready command groups. Hold
  manual commands at zero and send capture CONFIG, capture ARM and TESTGEN START
  once. A refusal aborts a capture configured by that run. A missing START reply
  sends STOP.
- **Release.** Release the hold after TestgenDone or STATUS establishes that the
  signal ended. When STOP is pending, wait for it to land and for the signal to
  stop. A fresh frame returns a commandable target to zero.
- **Ends.** Stop retains the capture, and DISARM marks it as cut. Boot, link loss
  and close end the run without further device calls.
- **Locks.** Lock mode, Revert and Restore during a run. With Auto re-run
  disabled, lock gains too.

## Tune sessions and auto re-run

- **Auto re-run** uses the Run path while Tune is visible, after gains settle for
  0.5 seconds and differ from the last run. It requires an explicit Run under
  this window's current ARM. DISARM, faults, Boot, link loss or changing
  controller require a new Run.
- **A gain change during a run** sends STOP and ABORT once, discards the run and
  holds the controller at zero until STATUS confirms the signal stopped.
- **`params_ready`.** For a controller offering it, Tune and Identify wait up to
  five seconds for the controller to acknowledge the latest gains before setting
  up capture and starting the test signal. Stop, a changed ARM or a lost lease
  cancels the wait.
- **Opening a session** changes only local state and requires a new Run before
  Auto re-run. Restore matches controller type, label and gain names, then
  checks value types and ranges.
- **Files** ([session codec](backend/tune_session.cpp)) use versioned JSON with
  validated input, and imported strings render as plain text. Save, Open and
  CSV export use the [embedded picker](#embedded-file-picker), also while armed,
  and work in the background.
- **One session file at a time.** While a save, open or restore runs, the
  Session card names it and offers Stop waiting; tuning goes on. A stopped open
  is dropped; a stopped save that still reached the disk is reported.
  - A save clears the unsaved mark only if nothing changed since it started.
  - An open is refused if the session changed after the user chose to replace
    it, or if a run, a gain write or a closed connection stands in the way when
    the file is ready.
  - After a device change a save only reports its result.
- **Recovery** autosaves a copy after one second of changes and writes
  immediately on device change or close. A recovered file stays available until
  the operator chooses Restore or Discard, except that a newly recorded run can
  replace it. Opening or saving another session leaves the offer and its file,
  and so does a Restore that can't read the file. Without an offer, explicit save
  and open fence pending writes before removing the recovery file, as Discard
  does. A save removes it only when it cleared the unsaved mark. The recovery
  folder is the GUI's own: a session can't be saved there, and this device's file
  there is opened only through Restore.

## Plant identification

1. **Confirm.** Require the operator's confirmation that the actuator can move
   freely and this window's accepted ARM. DISARM, controller change and
   reconnect clear confirmation. Identification requires a commandable input
   ([module naming conventions](../../docs/adding-a-module.md)) and does not
   grant permission for Auto re-run.
2. **Start.** Hold manual commands at zero. Read the current mode from the
   device, write the selected open-loop mode if needed, and stop setup on
   refusal. Send CONFIG, ARM and START once. START requires the same ARM
   generation that authorized the step.
3. **Write the mode back.** After the signal stops, send a fresh zero before
   releasing the hold. Restore the previous mode while the controller is still
   held. A local configuration block delays write-back. An unexpected boot or
   link loss can interrupt write-back. On link loss, report that the mode may
   still be set.
4. **Locks until write-back finishes.** Block gain and mode edits, Restore,
   Revert, Run, Auto re-run, Open, Save, reboot, Rename and firmware operations.
   Disable Disconnect with an explanation, and answer a window-close attempt
   with a notice to try again after cleanup. Stop and DISARM stay available.
   Keep the current Tune tab during this interval.
5. **Fit.** Fit responses on a worker, using the captured input transition to end
   the fit window. Only the operator's Apply writes suggested gains, as one live
   batch with a history entry. Suggestions require an open-loop step, a settled
   response, a steady start, a usable fit and positive gain.

## Tests

- Run `ctest --preset linux -R '^gui-'` from the superbuild, or use the Windows
  preset. Filter a QtTest executable by test function when isolating a failure.
  The [GUI checks](../../docs/development.md#gui-shell-checks-h2a-2) describe
  virtual-device coverage and the packaged GUI smoke checks.
- The style gallery runs interactively or writes both themes with
  `drivelink-style-gallery --out shots/`.
- [qmllint](../../docs/development.md#qmllint-hostguiqmllintini) checks the style module
  ([`style/`](style) and [`Theme.qml`](theme/Theme.qml)) on Linux; one warning fails it.
- Screenshot tests use the offscreen software renderer. Wait for
  `waitForItemPolished` before clicking inside a newly opened popup so its
  positions have settled.

**Bench cases** run only when their environment variables are set. All but
`benchRemote` and `benchDiscovery` need `DRIVELINK_GUI_BENCH_ENDPOINT`. Read the
test function for the optional inputs and the
[open hardware checks](../../plans/hardware-checks/README.md) for operator
prerequisites.

| Case | Inputs and prerequisites |
|---|---|
| `benchBoard` | Normal firmware on the bare board, with no pending or unsaved edits. The case restores layout and name |
| `benchDeviceSettings` | The board or a vdev. Types a new `limits.loops` in the Device settings card, saves, reboots and restores it the same way |
| `benchLinkTrial` | `DRIVELINK_GUI_BENCH_LINK_TRIAL=1` (opt-in). Auto-detect connects, runs a baud trial and confirm, and restores the original rate. With `DRIVELINK_GUI_BENCH_BAD_PINS=TX,RX` (ask before driving pins) it also checks a 120 s bad-pin revert |
| `benchMonitor` | Compares delivered sample rate and losses at several loop rates and restores the board |
| `benchCommand` | `DRIVELINK_GUI_BENCH_INPUT`, optionally `DRIVELINK_GUI_BENCH_VALUE` (default 0.1, keep it small), `DRIVELINK_GUI_BENCH_RESPONSE` and `DRIVELINK_GUI_BENCH_MIN_RESPONSE`. It arms and commands the input with the sliders |
| `benchTune` | `DRIVELINK_GUI_BENCH_STAGE_MOCK=1` (a mock fixture), or a selected controller `DRIVELINK_GUI_BENCH_TUNE` and `DRIVELINK_GUI_BENCH_TARGET`. A real motor needs the first-run procedure: wheels off the ground, a current-limited supply, a hand on the power |
| `benchIdentify` | `DRIVELINK_GUI_BENCH_IDENTIFY`, the controller |
| `benchCalibration` | `DRIVELINK_GUI_BENCH_IMU`, the instance with the calibration panel |
| `benchRemote` | `DRIVELINK_GUI_BENCH_AGENT` and `DRIVELINK_GUI_BENCH_TOKEN`: a board behind an agent |
| `benchDiscovery` | `DRIVELINK_GUI_BENCH_DISCOVER` (the agent's instance name) and `DRIVELINK_GUI_BENCH_TOKEN` |

**Packaging.** Use the installer validation check for Windows staging and Inno
Setup, and the Debian and installed-package checks for Ubuntu
([validation matrix](../../docs/development.md#validation-toolsvalidatepy)).
Distribution and licence rules live in the [host rules](../CLAUDE.md#distribution).

## Shell screenshots

The app's `--out DIR` writes four PNGs (2560×1440 and 1920×1080, Dark and
Light), waits for live state with a timeout, then disconnects. It does not
inject faults or provision a supplied device.

| Option | Use |
|---|---|
| `--endpoint URL` | The device, except for `connect`, `firmware` and `settings` |
| `--screen NAME` | See below |
| `--expect-state` | `ready`, `fault`, `safe` or `lost` |
| `--settle MS` | Waits before capturing (loop run time needs about a second) |
| `--settings FILE` | Isolates recent devices |

| Screens | Options and limits |
|---|---|
| `connect`, `firmware`, `settings` | No endpoint needed. The Firmware page has no list in a render run |
| `device`, `drawer`, `dialog`, `rename`, `reset` | |
| `device-settings` | Device with the Device settings card open and scrolled to it. It changes `status.rate_hz` live |
| `layout`, `layout-review`, `layout-add-instance`, `layout-add-loop`, `layout-auto-assign`, `layout-assign-all`, `layout-assign-all-review` | `--select TYPE:INSTANCE`, `--action KEY`, `--panel` |
| `monitor`, `monitor-paused`, `monitor-budget` | `--plot KEY,...`, `--rate LOOP:DIVIDER,...`, `--window S`, `--command` |
| `tune`, `tune-running`, `tune-disarm`, `tune-ab`, `tune-identify` | `--tune`, `--tune-set`, `--signal`, `--tune-runs`, `--identify`, `--identify-response`. The screens `tune-running`, `tune-disarm` and `tune-identify` and the options `--tune-runs` and `--identify` arm the device: only a `tcp://` vdev endpoint |
| `unsaved`, `notice` | They rename (and reboot) the device: only a `tcp://` vdev endpoint |
| `update-picker` (the file picker with the file selected), `update` (the Files tab with it), `aux-update` (the same for the first aux) | `--image FILE`, chosen in the picker like a user does |
| `update-writing`, `update-confirmed`, `aux-update-writing` (the first aux) | `--image FILE`. They install firmware: only a `tcp://` vdev endpoint |
| `restore` (the differences of a backup) | `--image FILE`, the backup. Nothing is written |
| `aux-controllers` | The layout needs an aux controller, running or staged |

### Remote screens

They go through `drivelink-agent`: `--agent HOST:PORT --token T --device ALIAS`
(`--client-name`, `--take-lease`) with `device`, `tune`, `monitor` or `drawer`,
and:

| Screen | Shows |
|---|---|
| `agent-connect` | The Agent tab's device listing; `--agent`/`--token` optional |
| `agent-failure` | The failed connect |
| `lease-take`, `lease-release`, `revoked` | On Device, or on Tune with `--tune`; the last two need `--take-lease` |
| `live-edit` | `--live-edit KEY=VALUE`, on Tune with `--tune`, else Layout |

With `--take-lease` the app prints `GUI LEASE MINE` once the lease is this
window's so a script can sequence another client.

The Linux-only `host/gui/tests/remote_scenarios.py` (not a CTest) provisions one
sample vdev, starts the agent and raw clients that play ROS or a second GUI
(`agent_integration.RawClient`) and renders its scenarios into
`OUT/<scenario>/`. In WSL, with `$B` the superbuild's build directory:

```sh
python3 host/gui/tests/remote_scenarios.py --gui $B/gui/app/drivelink-gui --vdev $B/vdev/drivelink-vdev --agent $B/agent/drivelink-agent --out DIR [--only NAME...]
```

### Local campaign

From the repo root on Windows, put Qt's MinGW `bin` and Qt's `bin` first on
`PATH` (`C:\Qt\Tools\mingw1310_64\bin` and `C:\Qt\6.12.0\mingw_64\bin` by
default; `python tools/doctor.py --for host` prints where this PC has them):

```powershell
python host/gui/tests/scenarios.py --gui host/superbuild/build/windows-mingw/gui/drivelink-gui.exe --vdev host/superbuild/build/windows-mingw/vdev/drivelink-vdev.exe --backend host/superbuild/build/windows-mingw/gui/gui_backend_tests.exe --out build/gui-scenarios
```

- It defaults to offscreen/software rendering, runs the backend checks when
  `--backend` is supplied, and renders four dimension-checked PNGs per scenario
  into separate folders.
- It writes firmware packages that vdev and its simulated aux take
  ([sim_package.py](../test/sim_package.py)), and a backup for `restore`. Three more render
  `aux-controllers`: `aux-staged` before the reboot, `aux-unfinished` after a
  killed CLI left an update behind, and `aux-bootloader` after that update was
  aborted.
- The Layout and Monitor scenarios first build a three-loop sample on vdev with
  `drivelink-cli` (next to vdev, or `--cli`), save and reboot it, and stage
  changes for the pending ones. `--only NAME...` picks some.
- `--smoke` renders only Connect and Device; CTest uses that subset on both OSes
  (`gui-screenshots`).
- `drivelink-gui` checks all its options before the window opens, so a refused
  command line loads nothing and creates no `--out` folder
  (static_analysis/D-74). `gui-options` checks each refusal.
- On Linux use the CTest-resolved executable paths
  (`ctest --preset linux -N -V -R '^gui-'` from `host/superbuild`).
