# Distribution — Decisions of DU9c

Taken with the user in the planning of [DU9c](../phase-du9c.md).

| Id | Date | Area | Decision |
|---|---|---|---|
| D-DU9c-1 | 2027-01-02 | Fault | **Firmware may be installed while a fault is latched, and the plan says so.** The library, the CLI and the page refuse only while the device is armed, as the firmware does. Otherwise a board with a lasting fault could only be updated by cable. Chosen over allowing it only for a fault that can't be acknowledged, and over refusing it. Supersedes D-DU9a-7. |
| D-DU9c-2 | 2027-01-02 | Layout | **Files are a third tab beside Release and Main, and "Restore a backup…" is a card of the same page.** One row for each controller, and a checkbox that trusts the source of the files before Install. A dialog shows the differences of a backup first. The user approved a mockup. |
| D-DU9c-3 | 2027-01-02 | Restoring | **A backup of another device can be restored after an extra checkbox,** which says that pins and calibration may not fit. It helps when a board is replaced. Chosen over refusing it and naming the CLI's `--force-device`. |
| D-DU9c-4 | 2027-01-02 | Aux | **A cut aux update is aborted on the Aux page and then installed again.** The aux waits in its bootloader meanwhile. Chosen over going on with it from the Firmware page, which would be an exception to the rule that an active update blocks everything. Partly supersedes aux_controller/D-42: the GUI offers no Continue. |
| D-DU9c-5 | 2027-01-02 | Removal | **Two things of the old dialogs stay only in the CLI:** installing without the confirmation (`ota-upload --no-confirm`) and an aux image of another version than its main (`aux-update`). Accepted with the plan. |
