# GUI file picker — Planning agenda

The picker will replace the seven Qt Quick file dialogs in the DriveLink
desktop GUI. It will live in the DriveLink window and use the existing
design system. The approved scope is in [Decisions](decisions.md).

| Area | State | Questions and evidence |
|---|---|---|
| Scope and ownership | decided | `gui_file_picker`, phases `FP0`–`FP3`, developed on this PC. Include open file, save file, select directory and drop-to-select. Windows and Linux are the supported targets. |
| Escape and safety | decided | Preserve the focused-picker Escape exception, clickable DISARM and the image-only ARM inhibit. Verify focus ownership in [SafetyKeys](../../host/gui/backend/safety_keys.cpp), including child controls and the [window-frame route](../../host/gui/app/Shell.qml#L152). |
| Component and filesystem model | partly | Form one shell-owned picker fed by caller requests, with a typed Qt backend. Choose the first-phase approach for background listing, cached metadata, path checks and storage discovery. Verify loading, failures, cancellation and stale replies before choosing the final model. |
| Layout and accessibility | open | Adopt the shell scrim and existing theme controls. Decide how Places collapses, which navigation and sort controls are visible, and whether gallery screenshots suffice for design review. Verify keyboard focus, accessible names and the status-bar boundary. |
| Locations and persistence | open | Choose standard places, mounted volumes and the extent of remembered folders or favorites. Preserve Tune's session-folder context and agree on fallback when a remembered path is missing or offline. |
| Save, validation and drop | partly | Confirm the final normalized path and preserve folder creation. Decide how to report failures and handle a target that changes during overwrite confirmation. Verify a drop is only a selection, and that every mode goes through the same validation as typed and clicked paths. |
| Migration and verification | partly | Inventory: [main and aux images](../../host/gui/app/Shell.qml#L624), [Tune open/save/export](../../host/gui/app/TunePage.qml#L62), [IMU import/export](../../host/gui/modules/imu.i2c/CalibrationPanel.qml#L88). Agree phase boundaries, GUI responsiveness checks, installed-package checks and agent documentation changes. |
