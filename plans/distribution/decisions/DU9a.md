# Distribution — Decisions of DU9a

Taken with the user in the planning of [DU9a](../phase-du9a.md).

| Id | Date | Area | Decision |
|---|---|---|---|
| D-DU9a-1 | 2027-01-02 | Layout | **Firmware is an item of the navigation rail, above Settings, and opens without a device.** Boards and versions stand on the left; the verdict, the steps, the changelog and Install on the right. Confirming and progress use the shared update dialog. The user approved a mockup. |
| D-DU9a-2 | 2027-01-02 | Phases | **DU9c takes local files, restoring a backup and the removal of the two old image dialogs.** "Choose image…" works as before until then. Chosen over one phase of about 7000 lines. |
| D-DU9a-3 | 2027-01-02 | Safety | **The GUI hands its link over to the library for an installation,** because `Updater::run()` opens the device itself. It first checks that the device is disarmed and that no other client holds the lease, and it connects again afterwards. DISARM is disabled meanwhile, as without a link; the device refuses ARM during an update. Chosen over a second installation path on the GUI's own session. |
| D-DU9a-4 | 2027-01-02 | Channel | The page opens on the channel chosen in Settings. Its own tabs change only what the page lists and aren't stored. Chosen over a second setting. |
| D-DU9a-5 | 2027-01-02 | Install | The backup is a checkbox, on by default: a device whose configuration can't be saved must still be updatable. "Update only the main controller" shows when an aux has no package, with the warning that ARM stays blocked. |
| D-DU9a-6 | 2027-01-02 | Network | Opening the page gets the list, at most once an hour; Refresh gets it at once. Render runs never do. |
| D-DU9a-7 | 2027-01-02 | Fault | **The page installs nothing while a fault is latched, and says so.** The firmware would allow it, as the old image dialog does. Whether a board with a fault that can't be acknowledged may be updated is open for DU9c. |
