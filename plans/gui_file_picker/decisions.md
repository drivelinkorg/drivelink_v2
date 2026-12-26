# GUI file picker — Decisions

Decisions agreed with the user, in order.

| Id | Date | Area | Decision |
|---|---|---|---|
| D-1 | 2026-12-25 | Name | Use `plans/gui_file_picker/`, phase prefix `FP`, and the `main` branch model. The plans branch is `gui_file_picker-plans`. |
| D-2 | 2026-12-25 | Escape and DISARM | Preserve the documented Escape exception while focus is in the picker: Escape cancels the picker or its overwrite confirmation without sending DISARM. Outside the picker, the existing DISARM route still applies. The red DISARM button stays live whenever linked. Firmware and aux image requests retain the existing disarmed-only entry gates and ARM inhibit. Preserve existing update, lease, Tune and IMU protections. |
| D-3 | 2026-12-25 | Release scope | The first release covers single-file Open, Save and Select Directory and supports drop-to-select. Drops select a candidate; they never accept it or invoke the caller by themselves. Migrate all seven current dialogs. No existing workflow needs Select Directory. |
| D-4 | 2026-12-25 | Execution | Develop on this PC, using Windows and WSL, Windows/Linux CI and vdev regression tests for device workflows. Desktop checks cover behavior the offscreen tests do not. The initiative is host GUI work and plans no physical-board step. |
| D-5 | 2026-12-25 | Architecture | Use a single shell-hosted QML picker and a typed C++ filesystem backend with existing Qt modules. Prototype `QFileSystemModel` first. Keep it only if it meets the loading, error, stale-result and responsiveness criteria; otherwise use a small worker-backed model of the current directory. |
| D-6 | 2026-12-25 | Layout | Center the picker under the status bar using the page scrim and a collapsible Places sidebar. Review the implemented states in the DriveLink gallery in both themes and at narrow sizes and display scales. Use the existing token and control set; no separate Figma pass. |
| D-7 | 2026-12-25 | Locations and settings | Use standard Places and mounted roots plus one last accepted folder per workflow in the existing app settings. A current Tune session's folder takes priority. Fall back to usable Documents or Home when the stored path is unavailable. No user-managed favorites in the first release. |
| D-8 | 2026-12-25 | Responsive acceptance | Move blocking filesystem reads, parsing and writes off the GUI thread as callers migrate. Preserve the existing device calls and GUI-thread model publication; discard stale results. Check the final normalized save target before writing and keep explicit overwrite confirmation. |
| D-9 | 2026-12-25 | File activation | Enter and double-click on a listed file set the candidate. Only the explicit Open or Save action accepts it. Folder activation navigates. |
