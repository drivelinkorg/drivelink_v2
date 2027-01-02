# Distribution — Decisions of DU10b

Taken with the user in the planning of [DU10b](../phase-du10b.md).

| Id | Date | Area | Decision |
|---|---|---|---|
| D-DU10b-1 | 2027-01-02 | Ubuntu | **The app downloads, the helper checks.** The app sends the signed index and the `.deb` files through standard input. The helper checks the signature and the hashes itself, as administrator, and apt fetches only Ubuntu's own packages. Refines D-8 and D-32. Chosen over a helper that downloads, which needs our HTTP code as root and the user's proxy, and over apt for the newest version, which makes two paths. |
| D-DU10b-2 | 2027-01-02 | Index | **The index lists the ROS packages of each version,** in format 1.1, so that the helper can check them too. They still have no package record. Partly supersedes D-38. A version without that list can't be installed on a PC with ROS packages. Chosen over refusing every such PC, and over leaving its ROS packages at another version. |
| D-DU10b-3 | 2027-01-02 | Going back | **After going back, an apt preference blocks exactly the version that was left.** Newer versions come through, and the next installation by the app removes the block. Chosen over holding the packages, and over a warning only. |
| D-DU10b-4 | 2027-01-02 | Ubuntu | **Each installation sets DriveLink's apt source to the channel of its version,** and the question before it says so. A button and a CLI command set the source alone. Chosen over touching the source only when asked. |
| D-DU10b-5 | 2027-01-02 | Going back | The version before is recorded at every upgrade, also one by apt, and is downloaded again when it is wanted. Chosen over keeping copies on the PC, which would cover only what the app installed. |
| D-DU10b-6 | 2027-01-02 | GUI | **The window stays open during an installation and then restarts itself.** The device is disarmed and disconnected first, as on Windows. Other DriveLink windows don't block it, because Linux keeps the files of a running program. A running agent isn't restarted, and the app says so. |
| D-DU10b-7 | 2027-01-02 | Tests | CI tests the helper and the text password prompt in containers. Ubuntu's graphical prompt is a deferred check for DU12. Chosen over a check by hand in this phase. |
