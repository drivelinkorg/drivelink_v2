> **Frozen record.** Moved unchanged from
> `6625d032:plans/gui_file_picker/decisions.md` when the initiative finished and never
> edited; its links are not checked (handbook/D-23). Outside `plans/`, cite a
> row as `gui_file_picker/D-<n>`. The index of every decision log is
> [README.md](README.md).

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
| D-10 | 2026-12-26 | Save target | The picker hands the caller the destination it checked, beside the URL, and the writer compares it with the disk right before the commit. A file that appeared or changed since then is not overwritten; the user chooses again. Decided by the agent in FP2 under the user's delegation. |
| D-11 | 2026-12-26 | File work after acceptance | A read or write runs as a background job that holds its path until it ends. A Tune session has one save or open at a time, with Stop waiting. Opening is refused if the session changed since the user chose Open; saving clears the unsaved mark and the recovery file only for an unchanged session. Closing the app waits at most five seconds for Tune's writes and as long for a panel's. Decided by the agent in FP2 under the user's delegation. |
| D-12 | 2026-12-26 | Replacing an image | The firmware and aux image reviews stay open under the picker for Choose another, and cancelling the picker returns to the review. The disarmed-only entry gate of the first choice also applies to a replacement; Choose another shows the reason while it is closed. The ARM inhibit covers an image request from opening the picker until it closes. Decided by the agent in FP3 under the user's delegation. |
| D-13 | 2026-12-26 | Image inspection | An accepted image is read and checked in a background job, one at a time, while the review shows that it is reading. The result counts only for the same connection and boot, with the entry gate still open and the aux still in the running layout. Otherwise the review says why and the image is not kept, so nothing can be installed until the user chooses again. ARM is not inhibited during the read; arming refuses the result. Decided by the agent in FP3 under the user's delegation. |
