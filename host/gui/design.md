# GUI design rules

What a GUI change must respect: the ground rules, the design decisions in force,
the states each area covers and the screen map. For the code see the
[GUI README](README.md), for motion and safety the [GUI rules](CLAUDE.md), and
for Figma work the [Figma guide](design-figma.md).

The designs are in two Figma files (team `drivelink`):
[DriveLink GUI](https://www.figma.com/design/49NRHfKe8rOoVlloLLCqLh) has the
design system and the screens, and
[DriveLink GUI – Flows](https://www.figma.com/board/bB3a7SnibAjHCvw6wuLPlO)
(FigJam) the screen map and the key flows.

## Ground rules

- **Generic.** No screen is built for a particular module. Everything shown comes
  from the descriptors: types, instances and labels, items with kind, type,
  unit, range, enum names and flags, diag codes with names and severity. Designs
  use a sample device but must work for any type.
- **Safety first.** Arm state and DISARM are visible and one click (or one key)
  away on every screen, in every state. Anything that is refused while armed
  looks disabled while armed and says why.
- **Every refusal explains itself.** `ARM` refused, a param clamped, a batch
  rejected (`CrossLoopBatch`, `StagingBusy`, `LockedWhileArmed`), a layout op
  rejected (`GpioConflict`, `LabelInUse`, `LoopMismatch`): the UI shows the
  reason next to the thing that was refused.
- **Pending vs live.** `reboot_required` params and layout ops go to a pending
  copy; live params apply at once. The two must never look alike.
- **Unsaved vs saved.** `nvs_dirty` means live changes are not in NVS yet. SAVE
  and REVERT are always reachable while it is set.
- **Loops come from the device.** Loop names and the loop count come from the
  device; nothing may assume `control` and `sensor`.

## Visual language

| Topic | Rule |
|---|---|
| Components | Custom and small, named and shaped like Qt Quick Controls (Button, SpinBox, ComboBox, Switch, TextField, ...) so each maps to one QML control. Dense, desktop, data-heavy |
| Qt style | A custom DriveLink style built on the Basic style: each control's `background` and `contentItem` drawn from a `Theme` singleton holding the tokens; dark and light swap the token set |
| Tokens | Figma is the source of truth. Its variables cover colour, spacing, radius and type and are named for code (`color/bg/surface`, `space/4`, `radius/md`); a script writes the `Theme` singleton from the exported JSON |
| Theme | Dark first; tokens have dark and light modes, and screens are designed in dark and checked in light |
| Sizes | Screens are 2560×1440, and every one is also checked at 1920×1080 |
| Type | Inter for the UI, with tabular numerals (`font.features: { "tnum": 1 }`) on every live or editable number; JetBrains Mono for hex, IDs and raw frames. Both OFL, bundled in the Qt resources |
| Colour language | State colours are for state only: Disarmed neutral grey, Armed amber, Fault red, Pending violet, Unsaved yellow dot, Locked grey with a lock, ok/applied green. The accent (focus, selection, primary button) is blue. The DISARM button is always red |
| Plot series 2 | Its orange is close to Armed amber, so it never sits next to the arm state |
| Density | 32 px controls and table rows, 14 px body text, 4 px spacing grid |
| Icons | Bundled Lucide SVGs (ISC), typically at 16 or 20 px with a scaled 2 px stroke in one colour. Title-bar buttons size each glyph to a consistent visible width |

## Shell and safety

| Topic | Rule |
|---|---|
| App shell | A left nav rail (Device, Layout, Tune, Monitor, and Aux when the layout has an aux controller; Firmware and Settings at the bottom) and a top status bar on every screen |
| Status bar | Three zones. Left: the DeviceChip (name, ID, port), with the lease chip beside it in remote mode. Centre: the StateChip with the last-disarm reason, the Arm / Ack fault button, the faults badge and the Unsaved and Pending flags. Right: the red DISARM with Esc. The arm state keeps a fixed place in the middle; in a window too narrow for that, the centre moves left, so nothing covers DISARM. Then these give way, in this order: the device's ID and port, the reason, and the text of the faults and Pending badges (their icons stay) with the unsaved badge beside Save and Revert. The device's name and the lease chip stay |
| Title bar | The status bar replaces the system title bar on every OS (user decision 2026-12-25). The logo sits above the nav rail. Minimize, maximize and close take the top-right corner, with DISARM left of them behind a divider. They are neutral, also on hover: only DISARM is red |
| Moving the window | Dragging an empty area of the status bar moves the window; a double-click maximizes or restores it. No control, badge or chip does either, enabled or not, nor does the area around DISARM |
| DISARM key | Esc, always, on every screen, even while a text field has focus (the field's edit is cancelled too). On Windows it also works while the window is dragged. The exceptions are a drag on Linux, where the window manager takes the key, and a focus inside the embedded file picker, where Esc cancels the picker ([GUI rules](CLAUDE.md#disarm-and-dialogs)) |
| DISARM availability | While connected, DISARM is always enabled and red, also when the device is already disarmed or in Fault (sending it is harmless). It is disabled only with no link (no device, link lost, or an installation from the Firmware page, which needs the link for itself; user decision 2027-01-02) |
| DISARM over the agent | Any client may disarm, with or without the lease, so DISARM is enabled whenever the device is armed |
| Modals and DISARM | Dialogs and overlays dim the page with a scrim (`color/bg/scrim`, dark in both modes) that starts under the status bar, so the status bar and DISARM stay live above every modal |
| Arm blocked by the layout | Shown as ArmButton "Arm disabled" with the reason in the status bar, not as Fault |
| Save and Revert | While `nvs_dirty` is set, the status bar shows an Unsaved badge followed by small Save and Revert buttons: one click from any screen, disabled with a tooltip while armed |
| App updates | A newer DriveLink shows as a dot on the rail's Settings item and as one toast, never as a banner. The toast waits while the device is armed (user decision 2027-01-02) |
| Banners | Page-wide banners (safe mode, pending reboot, ROS driving, first boot) sit full width under the status bar, on every screen they apply to |
| Faults panel | A right-side drawer that opens from the status bar on every screen and leaves the page visible |
| Link lost | A modal over the dimmed, frozen page: the device stopped answering, the reason, Retry and Disconnect. The app doesn't retry by itself. The StateChip shows Offline |
| Reboot notice | An unexpected reset while connected shows a modal: reset reason, instances, safe-mode count, that the reboot disarmed, whether the model was reloaded, and that unsaved (live-only) changes were lost. A toast says the model was reloaded |
| Command group | The GUI sets up its own command groups at connect and sends keepalives, so `ARM` is never refused for "no command group" |

## Connect

- **Layout.** A centred 720 px card: tabs Serial / Agent, the port list, baud and
  Connect, then Recent devices (name, ID, port, firmware, last seen). The shell
  stays visible around it with the nav rail disabled.
- **Baud.** The combo lists Auto first (default), followed by all 8 firmware
  rates (115200..3000000). Auto passes `kBaudAuto` with the port or device's last
  rate as `last_baud`; Recent serial devices connect with Auto using their
  remembered baud as the hint (user decision 2026-11-25).

## Device

- **Layout** (user decision 2026-12-25). Two columns at every window size, each
  stacking its own cards, so a short card leaves no hole. Left: Loops, the
  device's identity, Device settings, System diagnostics. Right, narrower: Arming
  with the fault counts, Configuration, Firmware update. A remote connection's
  cards sit full width above both.
- **Loops and CPU load.** The loop table has one row per running loop (rate, run
  time, overruns), and there is one ProgressBar per core with its %. A rising
  overrun count is shown in the fault tone. The table is read-only; each row
  links to the loop on Layout.
- **Rename.** A pencil button next to the device name opens a small Dialog with a
  TextField and the rules. The name applies at once and is saved with the rest
  of the config on SAVE (it sets Unsaved), like a persist param.
- **Firmware.** The card shows the version, the last update and a build that waits for Keep or Go back. Its button opens the Firmware page.
- **Limits.** The device reports its limits as system params. The GUI shows
  counts against them and disables Add at the limit.

**Device settings card** (user decisions 2026-11-24 and 2026-12-25)

- **Closed by default.** Only the title row shows, with the number of settings; a
  click opens the rest. The badges, the notes and the link trial stay visible
  while it is closed, and an edit that was refused, unanswered or clamped shows as
  "1 edit to check".
- **Open,** the settings take two columns of whole groups where they fit. A note
  too long for its row goes underneath.
- There is no Limits card: a row shows the running value when it differs from the
  saved or staged one, also while another client's lease blocks the row. The two
  limits that are no setting (max payload, capture memory) are identity rows.
- Rows come from the writable system params: ungrouped first, then a heading per
  name prefix. The card has no Save or Discard; the status bar and the pending
  banner do that.
- **Safe mode** is neutral, not pending: an info note in the card, the field
  shows the saved value, and the row says "Safe mode runs 4 · 6 after a normal
  boot". While the device reports no pending reboot the pending list leaves
  these rows out. Once something is staged it lists them all, because the device
  does not tell saved from staged per row.
- **Discard after Save.** DISCARD_PENDING does not undo a SAVE: the next boot
  still loads the saved values. A note in the card and one in the Discard dialog
  say so, and point to Save and reboot after discarding to keep the old values.

**Link trial** (user decisions 2026-11-25)

- **Before the reboot.** When any `link.*` setting is staged or saved, an inline
  warning note in the card explains the 30 s rate trial or 120 s pin trial (with
  wire-move instructions for pins). Reboot or Save and reboot opens a non-modal
  confirmation dialog above the page scrim (DISARM stays live) showing old → new
  link, trial window and wire-move prompt.
- **During the wait** (local or via agent) the non-modal Reconnect overlay shows
  the countdown badge/bar, old → new link, and a move-wires callout when pins
  changed.
- **Outcomes.** Confirmed and Reverted appear as dismissible banners in the card.
  Not reachable shows a non-modal fault overlay with Reset and esptool recovery
  hints and Retry (Auto baud).
- **Joining a trial.** Connecting to a device already in one shows a live
  countdown banner in the card with a Confirm link button, disabled with a lease
  tooltip for remote observers without the lease, because `LINK_CONFIRM` is
  exclusive.

## Layout

| Topic | Rule |
|---|---|
| Tree | Instances listed by loop, indented under the controller they are wired to, with a detail pane. Loop headers are selectable and show name, rate, a neutral Real-time badge when applicable, and budget % (run time divided by the period). CPU load remains per core (user decision 2026-11-14) |
| Instance detail | A header (label, type, loop, state, Rename, Remove), tabs Params plus the custom panel's tab when the type has one (`imu.i2c`: Calibration), and a right column of cards: Wiring, Signals (live), Actions |
| Loops | A loop is an instance of the built-in `loop` type. Selecting its header opens it in the detail pane like any instance: its params, its live statistics and the instances that run in it (user decision 2026-11-13) |
| Loop core | An enum (Core 0, Core 1, Any core); Any core is the default when adding a loop |
| Wiring picker | Lists every instance of the right type. Those in the same loop can be picked; those in another loop are listed disabled with the reason ("sensor loop; left_drive runs in control"). A `LoopMismatch` refusal from the device still shows on the row |
| Add | One Add button on the Instances card opens an Instance / Loop menu (user decision 2026-11-14). The Add instance dialog asks for the type, the label and (when there is a choice) the loop. Add stages it and selects the new instance; its pins and wiring are then edited in the detail pane, with unset wiring marked until it is filled |
| Auto-assign all | A button on the Instances card plans the pins and units of several instances together. It fills only what is unset; a Reassign switch may also move set ones, and only on instances the user selects then, because their pins may be wired. One review, grouped by instance, then one stage (user decisions 2026-12-24) |
| Loop at add | The dialog lists the loops the type may run in, by name: a type is `realtime: required`, `forbidden` or `any`, and a loop is real-time or not. The device's default (the lowest-numbered compatible loop) is preselected. With no compatible loop the dialog says so and offers Add loop |
| Remove | The device refuses to remove an instance that another one is wired to, and a loop that still holds an instance (`Referenced`). So Remove is disabled in those cases, and a tooltip names what must be rewired, moved or removed first. Nothing is staged and the layout does not go invalid (user decision 2026-11-13) |
| Pending review | The pending-reboot banner has Review, which opens a list of every staged change (adds, removes, labels, pins, wiring, old → new). There is no per-change undo, because `DISCARD_PENDING` drops everything: Discard all asks to confirm and lists what is dropped. Markers stay on the tree and the rows |
| Refused layout op | It is not staged; its row says why and names the clashing instance |

**Sources**

- A source is a reboot-required param that names a signal or input of another
  instance, in any loop. It gets its own row: a target picker, the sampled value,
  its age, and the states valid, stale, missing and not connected.
- Its value and age are ordinary signals named `<source>.value` and
  `<source>.age_us`; the GUI reads a source's state like any live signal.
- Validity comes from the age sentinel and the discovered instance state;
  `fresh` is not a wire signal.
- Invalid values are hidden, telemetry unavailable is told apart from no valid
  sample, a paused producer is never inferred from age alone, and a pending
  target never relabels the current live value.
- A source takes only signals and inputs of its value type (an i32 count cannot
  feed an f32 source).

## Tune

| Topic | Rule |
|---|---|
| Layout | Plot-centred, three columns: controller and gains · plot and run metrics · test signal, capture, runs and session |
| Sliders | A slider beside the numeric field for the controller gains on Tune and the inputs of Monitor's manual command. Generic param rows (Layout) stay field-only |
| Gain slider | Log scale over a window of ÷4 to ×4 around the value at the start of the drag, re-centred on release. Min and max can be typed, are clamped to the descriptor range, and are saved in the tuning session file. Sends live while dragging, at most every 50 ms (latest value), and once on release. Ticks on the track mark the saved (NVS) value and the gains of each visible run |
| Gain steps | Buttons ÷2, −10%, +10%, ×2 beside each gain. Keys: arrows 1%, Shift 10%, Ctrl 0.1%. Steps are percentages because gains span decades |
| Gain of 0 | The slider and the % steps are disabled with a hint to type a value first; once the gain is non-zero the log window works |
| Negative gains | When a gain's descriptor allows min < 0, the log slider and the % steps act on the magnitude and keep the sign; crossing zero is only by typing |
| Gain history | Every applied gain set is listed with its time and the run it produced; one click restores a set, and two sets can be compared A/B with their runs overlaid. Kept in the session file |
| Saved gains | Tune has no Save button of its own: Save and Revert stay in the status bar. The gains card has "Revert gains to saved", which sets the saved gains again live (a GUI action, not `REVERT`) |
| Run while disarmed | Run is disabled with an "Arm first" tooltip pointing to ARM in the status bar. Arming stays one click in one place; gains, the test signal and the capture can still be set up |
| Auto re-run | While armed with a test signal set up, a gain change starts the test signal and capture again once the gains have been still for 0.5 s; a run in progress is cancelled if a gain changes again. The new run is overlaid. The chip is on by default, but auto re-runs start only after the user has pressed Run ([sessions and auto re-run](README.md#tune-sessions-and-auto-re-run)), so a gain change never moves a motor before a run the user started |
| Run colours | Each run takes the next series colour when it is made and keeps it, so the plot, the runs table, the metrics and A/B match |
| Run overlay | The newest run in full colour, the two before it faded, plus pinned runs. Older runs stay in the list and the session file, hidden |
| Sessions | Saved as files on the PC: runs (capture, the params used and the test signal) can be named, overlaid, exported to CSV, and saved and opened as a session file |

## Monitor

- **Plots.** Stacked full width with one shared time axis, so pause and the
  cursors line up across plots; one plot per unit, Add plot adds one.
- **Link budget.** The signal browser shows what a signal would add to the link
  budget. Over 100 %, or without a free subscription group, the add is refused
  with the reason, and over budget with a one-click lower plot rate. Nothing
  changes by itself.
- **Manual command.** A panel sets inputs (`velocity_sp`, `duty_sp`, ...) by hand
  while armed, through the GUI's command groups.
- **Manual command slider.** Linear and symmetric around 0, from −limit to
  +limit. The limit starts at 25% of the descriptor max, can be raised up to it,
  and is remembered per input in the app settings. Releasing the slider ramps
  the setpoint back to 0 (dead-man); a per-input Latch toggle keeps the value
  instead. Esc still disarms.
- **Naming.** The toggle is Latch, not Hold, because "hold" already means an
  input left at its hold value (Remove and Hold all).

## Remote mode

- **Placement** (user decision 2026-11-13). The lease chip sits beside the device
  identity, and opens the Clients and lease card on Device. That card holds the
  client list and the Take / Release lease controls. The arm state stays
  centred.
- **Live params without the lease** are allowed. While another client (ROS) holds
  the lease, param editors stay editable behind a warning that the robot is
  being driven and changes apply live. Confirm the first edit, offering Don't ask
  again for this connection, and keep a persistent warning banner. Run and
  manual commands require the lease (user decision 2026-11-13).
- **Command group and lease.** A remote GUI observes first and creates its command
  groups only after a lease grant. Lease ownership is separate from the arm
  state: a grant leaves the board disarmed, and a revocation stops auto re-run
  and test starts.
- **History.** The agent keeps recent diag events and arm-state changes, so a GUI
  that connects later sees them in its Faults view. Captures stay with the client
  that ran them.

## Custom panels

The generic screens define the slot where a custom panel appears. The
[`imu.i2c` calibration panel](modules/imu.i2c/README.md) (BNO055 model) is the
reference (user decisions 2026-11-13).

- **Layout.** A dashboard with four live calibration levels, guidance and
  file/actions cards.
- **Files.** Import locally, review device/file details, then explicitly Apply to
  IMU. Read from IMU and Export are separate actions. Import alone sends nothing.
- **Orientation.** Numeric values plus a simple orientation graphic.
- **MPU6050 model.** Its own panel in the same tab: the orientation, a gyro-bias
  card with an inline "is the robot standing still?" step, and the last
  operation. It has no Figma frames and adds no control or icon (imu_i2c/D-67).
- **Lease and arming.** A calibration level of 3 is not an ARM permission. Remote
  calibration actions need the lease (decided 2026-11-14), not inferred from
  live-param permission.

## Firmware

- **Place** (user decision 2027-01-02, from a mockup; it has no Figma frame): an item at the bottom of the rail, above Settings, which also opens
  without a device.
- **Layout.** Left: the boards with their versions, then the versions of a channel. Right: the selected version with its verdict, what
  happens step by step, what is erased, the choices, Install and the changelog.
- **Files** is the third tab (user decision 2027-01-02): a row per controller with its file, Choose, Change and Remove. The checkbox about the source
  stands above Install.
- **Configuration backup** is the last card on the left. Its dialog lists the differences, old → new, before anything else can be done. The backup
  of another device shows a callout in the pending colour with its own checkbox.
- **One confirmation** in the shared update dialog, which then shows the steps, the progress and what was verified.
- A step that the user has to do first stands in the list of steps in the pending colour, and Install says why it is disabled.
- A command for the robot has a copy button.

## Settings

- **Updates** is the first card (user decision 2027-01-02; it has no Figma frame, and doesn't exist where DriveLink can't update itself). It shows the
  installed version, the last check, the channel, the newest version with its changes, and the way back. It has no list of older versions.
- **One step at a time:** Download, then Install and restart, which asks in the card, never in a dialog. While a device is armed the button is
  disabled and says why.
- The text of a new version comes from the network, so it is always plain text.
- Appearance, Connection and About follow.

## State inventory

The states each area must cover.

| Area | States |
|---|---|
| Connection | no ports found, port busy or open failed, connecting, loading the model (`GET_INFO` → version check → types → items → codes → instances → params, with progress), connected, link lost (Retry or Disconnect), reconnecting after a reboot the user asked for (automatic), protocol mismatch (refused, host and device versions shown), descriptor hash changed (model reloaded), device rebooted (Boot event: reset reason, instances ok and failed, safe mode) |
| Arm | Disarmed (with the last disarm reason: explicit, watchdog, lease lost, reboot), arming (request in flight), Armed, `ARM` refused with reasons (fault latched, `blocks_arm` code active, layout invalid, pending reboot, instance failed, safe mode, no command group), Fault (latched, with the code), `ACK_FAULT` refused (a `disarms` code is still active) |
| Device flags | `pending_reboot`, `nvs_dirty`, `layout_invalid`, `safe_mode`, `testgen_running`, capture state, config not loaded from NVS (defaults), no layout yet (zero instances, first boot), CPU load per core, loop overruns rising |
| Faults (diag) | active, cleared, history, severity, kind (record, latched, counter with its count), `blocks_arm` and `disarms` badges, per instance or device-wide, name and description from the device, from the agent's history (remote) |
| Param row | normal, edited (not sent), sending, applied, applied but clamped (applied value shown), rejected (non-finite, invalid enum), busy (`StagingBusy`, retry), cross-loop batch refused, pending reboot (staged vs current), locked while armed, read-only, changed since the last save (tracked by the GUI), a pin with its drive level beside it (what the level means, or a level rated below the bus clock). Types: f32 and integers with unit and range, enum, bool, `Ref` (picker), source (signal picker) |
| Instance | running, failed to start (`InitFailed`), invalid at boot (failed layout validation), left out (`DependencyMissing`), offline (safe mode), pending add, pending remove, label change pending, has an active fault |
| Loop | running (real-time or not), failed to start (its instances are `DependencyMissing`), offline (safe mode: no loop runs), pending add, pending remove, pending change (`realtime`, `core`, `priority`, `stack_bytes` need a reboot), rate changed live (unsaved), rate locked while armed, overruns rising, over budget (run time above the period), no loop at all (a saved empty layout) |
| Source | not connected, waiting for first sample, valid (value and age), stale (age above the displayed host threshold or a consumer limit), missing (the producer is not running), telemetry unavailable, pending (a new target after the reboot), refused (`BadRef`, `WiringCycle`, `Capacity`). `fresh` is internal to the module and is not a separate wire signal |
| Layout op | accepted (pending), rejected (`GpioConflict`, `LabelInUse`, `LoopMismatch`, wrong `Ref` type, empty label, `Referenced` on a remove, `Capacity` when the loop or instance limit is reached), discard pending |
| Action | idle, running, done with outputs, failed (result, detail), refused while armed (`paused` actions on an instance in a real-time loop) |
| Capture | not configured, Idle, Armed (waiting for the trigger), Triggered (recording), Done, reading (progress), read failed, config over capacity |
| Test signal | stopped, running (progress), stopped by disarm, refused (not armed, target not a testgen input) |
| Manual command | no command group, inputs held, sending (keepalive when idle), disabled with the reason (not armed by this window, another owner, setup failed), held at 0 while a param write is in flight, refused inputs listed with the reason |
| Live plots | subscription groups used (n of the limit), link budget %, packet loss (counter gap), paused, signal from a stalled loop |
| Tune session | new and unsaved, saved to a file; per run: visible or hidden, colour, params snapshot, differs from the current params; export to CSV |
| OTA | waiting to confirm (keep or go back), rebooting, confirmed, rolled back, didn't come back, failed |
| Firmware page | no device, waiting until it is disarmed, reading, can't be read, an older device; list loading, none yet, failed, from before (offline); a version fits, fits with a note, needs a step first, doesn't fit, withdrawn, installed, downloaded; downloading, installing, installed, a file: none chosen, reading, can't be used, chosen, source not trusted yet; not confirmed (keep or go back), kept, cancelled, failed before or after a change |
| Aux controller | no aux in either layout (no page), staged (no status, no update), no link, connecting, configuring, running, held in reset, in its bootloader, updating, no fresh sample, a refusal in words; board not chosen, chosen, reported by the aux |
| Aux update | none, unfinished (abort, or the way to the Firmware page), a recovery, being aborted, aborted, abort failed |
| Configuration backup | no device, blocked with the reason, reading, unreadable, doesn't fit, no differences, differences, of another device, restoring, restored (restart or not), failed, unknown how much was restored |
| Safe mode | banner on every screen; allowed: edit layout and params, factory reset, OTA, exit safe mode; ARM unavailable |
| Agent (remote) | agent unreachable, agent version mismatch, connected but no device on the agent, client list |
| Lease (remote) | nobody holds it, held by me, held by ROS (driving), held by another GUI, requesting, granted, revoked (and by whom), lost when I disconnect, param edit while another client drives (warning) |

## Screen map

- **Connect:** serial port or agent address → loading the device model → the
  shell. A protocol mismatch stops here.
- **Shell, on every screen:** status bar (connection, arm state, ARM / DISARM /
  acknowledge, faults, save / revert / pending reboot, lease chip) and nav rail.
  A faults drawer opens from the status bar. Overlays for link lost, device
  rebooted and safe mode.
- **Device:** info, loops and CPU load; device settings; faults and history;
  reboot and factory reset; firmware update; clients and lease (remote).
- **Layout:** instances grouped by loop; add and remove instances and loops;
  instance detail with the param table, wiring pickers, source rows, actions and
  the custom panel slot; loop detail.
- **Tune:** controller and gains; test signal and capture; runs and overlay;
  session file; plant identification.
- **Monitor:** live plots, signal browser, manual command.
- **Firmware:** boards, versions of a channel, installation; from the bottom of the nav rail.
- **Aux:** the aux controllers; per aux its live status, settings, board,
  channels and firmware update; shown only when the running or the pending layout
  has one.
- **App settings:** from the bottom of the nav rail.

The key flows are in the FigJam file, one section each: connect and load, arm
state machine, fault and acknowledge, edit a live param, first-boot layout with
save and reboot, tune run, plant identification, safe mode recovery, firmware
update, remote lease handoff (sequence), link lost and device rebooted.
