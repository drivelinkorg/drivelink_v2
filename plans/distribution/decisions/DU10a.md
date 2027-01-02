# Distribution — Decisions of DU10a

Taken with the user in the planning of [DU10a](../phase-du10a.md).

| Id | Date | Area | Decision |
|---|---|---|---|
| D-DU10a-1 | 2027-01-02 | Phases | **DU10a adds the CLI's `app` commands,** because they need the installer code. DU4b runs in parallel and keeps `versions` and `firmware`. The first of both PRs to merge brings libcurl into the Debian packages and the notices of Monocypher and miniz. Partly supersedes D-50. Chosen over DU4b adding them over an interface, and over waiting for DU4b. |
| D-DU10a-2 | 2027-01-02 | Ubuntu | **The check, the notice and the card are off on Ubuntu until DU10b.** The shared code is built and tested there. Chosen over a notice that can't install anything. |
| D-DU10a-3 | 2027-01-02 | Installer | **The setup stops, before it changes a file, while a DriveLink window is open or one of its programs is in use.** Until now a silent setup closed them, so `winget upgrade --all` could close a GUI that was driving a motor. Only the app's own update passes, after the app has closed itself. Chosen over going on closing them. |
| D-DU10a-4 | 2027-01-02 | GUI | The app card offers a channel, its newest version and going back. No list of all versions. Chosen over a list like the one of the Firmware page. |
| D-DU10a-5 | 2027-01-02 | GUI | A newer version shows as a mark on the rail's Settings item and as one toast, which waits while a device is armed. Chosen over a banner, whose place belongs to safe mode and pending reboots. The card stands first in Settings and has no Figma frame. |
| D-DU10a-6 | 2027-01-02 | Going back | **Every setup keeps a copy of itself and of the one it replaces** in the program folder, also when it was started by hand or by winget. Going back is one step: nothing older is kept afterwards, and the version that was left isn't offered by itself again. Refines D-24. Chosen over switching between the two. |
| D-DU10a-7 | 2027-01-02 | Settings | The settings file has a format number. One copy is made before the first start of another version, without the agent tokens, so that forgetting a token stays complete. A version that meets a newer format uses the copy. Chosen over a full copy. |
| D-DU10a-8 | 2027-01-02 | Tests | The administrator prompt of an all-users installation is checked by hand with the user on the development PC, with a test setup of its own `AppId`. CI can't show the prompt. Chosen over leaving it to DU12. |
