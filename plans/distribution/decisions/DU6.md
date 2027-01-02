# DU6 — Decisions

Decisions of phase [DU6](../phase-du6.md), taken with the user. Append only.

| Id | Date | Area | Decision |
|---|---|---|---|
| D-DU6-1 | 2027-01-02 | Flash tools | **The chip's own ROM loader writes the flash, without Espressif's stub.** It never failed in the trials of DU1, and CI tests the way that users get. It costs about 4 s for each flash (12.5 s against 8.5 s on a real board). A part that fails is written once more, then the command stops. Chosen over the stub with the ROM loader as fallback, and over the stub alone. |
| D-DU6-2 | 2027-01-02 | Safety | **A board is reset only when the user asks for it.** Identifying a board that doesn't answer needs a reset, which stops what it runs. `firmware find --port` does that for the one named port. `firmware recover --port` without `--yes` touches nothing and names the reset in its plan. Chosen over a reset for the plan as well, and over no step that only identifies. |
| D-DU6-3 | 2027-01-02 | Images | **Without `--image`, a recovery takes the image whose descriptor is on the board, and the generic main's for a board that is blank or can't be read,** with a note that an aux needs `--image`. Chosen over requiring the name for a blank board, and over always taking the generic image. |
| D-DU6-4 | 2027-01-02 | Hardware | **The check on the bare main S3 runs in DU6,** because QEMU shows neither the automatic reset nor our port for Windows. The S3 aux and a real port on Ubuntu stay deferred to DU12. Narrows D-25 for this phase. Chosen over deferring all of it, and over a Part 2. |
| D-DU6-5 | 2027-01-02 | Safety | A board with secure boot, flash encryption or secure download mode is refused. DriveLink has no image for one. Accepted with the plan. |
| D-DU6-6 | 2027-01-02 | Flash tools | Parts that are on the board already are skipped. The others are written with the app first and `ota_data` last, so that a cut in the app can leave the old firmware in the other slot bootable. Accepted with the plan. |
| D-DU6-7 | 2027-01-02 | CLI | `firmware install` uses the cable when OTA can't update the device, or with `--cable`. Without the reset circuit, and over the S3's native USB port, the CLI prints the steps with the buttons and waits up to 60 s for them. It asks no question (D-DU4b-5). Accepted with the plan. |
| D-DU6-8 | 2027-01-02 | Verification | An S3 main is verified by its answer with the new build ID. An S3 aux has no link of its own, so the MD5 of each part is all that is checked; its main shows the rest. Accepted with the plan. |
| D-DU6-9 | 2027-01-02 | Safety | **Only a command that asks for a full erase does one.** An installation that was cut passes on its image and version, not its erase: the user may have configured the board since. Its plan is dropped once every part is checked, also when the firmware doesn't answer. From the PR review. Chosen over completing the full erase. |
| D-DU6-10 | 2027-01-02 | Flash tools | The start of the app is erased first and written last, so that an app that was cut isn't taken for a complete one. Refines D-DU6-6. From the PR review. |
