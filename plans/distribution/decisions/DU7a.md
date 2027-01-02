# DU7a — Decisions

Decisions of phase [DU7a](../phase-du7a.md), taken with the user, but for D-DU7a-7 to 10, which were taken while building and are up for review in the PR. Append only.

| Id | Date | Area | Decision |
|---|---|---|---|
| D-DU7a-1 | 2027-01-02 | Phases | **DU7 is split.** DU7a builds DFU in the library, its fake loader, the udev rules and libusb's packaging. DU7b builds boards in a loader in plans and the CLI, the kept plan and the Windows driver step. Chosen over one PR of about 4300 lines. |
| D-DU7a-2 | 2027-01-02 | Dependencies | **Windows builds libusb 1.0.30 from its official source archive,** pinned by SHA-256, as a DLL. Ubuntu uses its own package. Chosen over libusb's binaries, which its release calls provided as is, and over WinUSB without libusb, which would be a second USB layer. |
| D-DU7a-3 | 2027-01-02 | H723 | **When an unfinished update in the H723's journal replaces the app that DFU wrote, DriveLink writes it once more.** DFU can't reach the journal, and the loader has settled it after that start. A board that doesn't answer needs the user to enter DFU again. Chosen over stopping with an explanation, and over a change to the loader. |
| D-DU7a-4 | 2027-01-02 | Hardware | **DU7a flashes both boards once on the bench,** so that the client meets real ROM loaders before DU12. The full list of cases stays there. Partly supersedes D-25. |
| D-DU7a-5 | 2027-01-02 | Permissions | The udev rules give access to the user who is logged in at the PC (`uaccess`), not to a group. Accepted with the plan. |
| D-DU7a-6 | 2027-01-02 | DFU | A loader or bootloader that the board has already isn't written again, so that a cut can't damage it. Accepted with the plan. |
| D-DU7a-7 | 2027-01-02 | H723 | **DriveLink confirms the build when the H723 runs it on trial after DFU.** A cut update of the same build, still in the journal, makes the loader install that one on trial, and the next restart would go back to the older build. Found with the loader's own engine in the test. |
| D-DU7a-8 | 2027-01-02 | DFU | **The chip's ROM has to say which chip it is.** The F401 has the F411's flash layout, so a board whose ID byte can't be read is refused. |
| D-DU7a-9 | 2027-01-02 | DFU | What an app can't start without (the H723 app's first sector, the F411's record) is erased first and written last, and of the H723's sector the first 1 KB comes at the very end. So a cut in that sector leaves no half app that starts either. |
| D-DU7a-10 | 2027-01-02 | F411 | **The F411's new build is checked by the GNU build ID in its image**, because its console prints that one and not the descriptor's `build_id`. Found on the bench. The firmware stays as it is. |
| D-DU7a-11 | 2027-01-02 | H723 | **An H723 with the first ROM loader, V9.1, is refused**, because that loader describes its flash wrongly and the H743 shares its ID. The description has to match exactly, without two banks or anything left over. Those boards need ST's programmer. Taken with the user after the PR's review. |
| D-DU7a-12 | 2027-01-02 | H723 | **Old data behind the new app is erased too.** The loader records an app that came over DFU with all data in the app's place. When that data changed later, it refused the same build for good. If the board has the same build already, the data stays, because the record may include it. Taken with the user after the PR's review. |
