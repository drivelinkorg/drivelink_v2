# GUI file picker — Decisions

Decisions agreed with the user, in order.

| Id | Date | Area | Decision |
|---|---|---|---|
| D-1 | 2026-12-25 | Name | Use `plans/gui_file_picker/`, phase prefix `FP`, and the `main` branch model. The plans branch is `gui_file_picker-plans`. |
| D-2 | 2026-12-25 | Escape and DISARM | Preserve the documented Escape exception while focus is in the picker: Escape cancels the picker or its overwrite confirmation without sending DISARM. Outside the picker, the existing DISARM route still applies. The red DISARM button stays live whenever linked. Firmware and aux image requests retain the existing disarmed-only entry gates and ARM inhibit. Preserve existing update, lease, Tune and IMU protections. |
| D-3 | 2026-12-25 | Release scope | The first release covers single-file Open, Save and Select Directory and supports drop-to-select. Drops select a candidate; they never accept it or invoke the caller by themselves. Migrate all seven current dialogs. No existing workflow needs Select Directory. |
| D-4 | 2026-12-25 | Execution | Develop on this PC, using Windows and WSL, Windows/Linux CI and vdev regression tests for device workflows. Desktop checks cover behavior the offscreen tests do not. The initiative is host GUI work and plans no physical-board step. |
