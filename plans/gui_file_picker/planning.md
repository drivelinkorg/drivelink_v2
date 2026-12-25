# GUI file picker — Planning agenda

Frozen after the planning rounds. The approved design is in
[Design](design.md) and [Decisions](decisions.md).

| Area | State | Questions and evidence |
|---|---|---|
| Scope and ownership | decided | `gui_file_picker`, phases `FP0`–`FP3`, developed on this PC. Include open file, save file, select directory and drop-to-select. Windows and Linux are the supported targets. |
| Escape and safety | decided | Preserve the focused-picker Escape exception, clickable DISARM and the image-only ARM inhibit. Verify focus ownership in [SafetyKeys](../../host/gui/backend/safety_keys.cpp), including child controls and the [window-frame route](../../host/gui/app/Shell.qml#L152). |
| Component and filesystem model | decided | One shell-owned picker and typed Qt backend. Prototype `QFileSystemModel` against the acceptance criteria in the design; use a worker-backed current-directory model if needed. |
| Layout and accessibility | decided | Centered under the status bar, with a page scrim, collapsible Places and existing theme controls. Review in the gallery and check the keyboard, accessible names, focus restoration and status-bar boundary. |
| Locations and persistence | decided | Standard places, mounted roots and last accepted folder per workflow. The active Tune session folder takes priority; unavailable paths fall back. |
| Save, validation and drop | decided | Confirm the final normalized path and preserve folder creation. Run blocking validation and file operations off the GUI thread. Drops select a candidate and use the same validation as typed and clicked paths. |
| Migration and verification | decided | FP1 builds the picker; FP2 migrates Tune and IMU; FP3 migrates main and aux images, verifies installed packages and updates the agent-facing GUI rules. |
