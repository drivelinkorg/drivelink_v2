# DU7a — Decisions

Decisions of phase [DU7a](../phase-du7a.md), taken with the user. Append only.

| Id | Date | Area | Decision |
|---|---|---|---|
| D-DU7a-1 | 2027-01-02 | Phases | **DU7 is split.** DU7a builds DFU in the library, its fake loader, the udev rules and libusb's packaging. DU7b builds boards in a loader in plans and the CLI, the kept plan and the Windows driver step. Chosen over one PR of about 4300 lines. |
| D-DU7a-2 | 2027-01-02 | Dependencies | **Windows builds libusb 1.0.30 from its official source archive,** pinned by SHA-256, as a DLL. Ubuntu uses its own package. Chosen over libusb's binaries, which its release calls provided as is, and over WinUSB without libusb, which would be a second USB layer. |
| D-DU7a-3 | 2027-01-02 | H723 | **When an unfinished update in the H723's journal replaces the app that DFU wrote, DriveLink writes it once more.** DFU can't reach the journal, and the loader has settled it after that start. A board that doesn't answer needs the user to enter DFU again. Chosen over stopping with an explanation, and over a change to the loader. |
| D-DU7a-4 | 2027-01-02 | Hardware | **DU7a flashes both boards once on the bench,** so that the client meets real ROM loaders before DU12. The full list of cases stays there. Partly supersedes D-25. |
| D-DU7a-5 | 2027-01-02 | Permissions | The udev rules give access to the user who is logged in at the PC (`uaccess`), not to a group. Accepted with the plan. |
| D-DU7a-6 | 2027-01-02 | DFU | A loader or bootloader that the board has already isn't written again, so that a cut can't damage it. Accepted with the plan. |
