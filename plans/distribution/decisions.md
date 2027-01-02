# Distribution — Decisions

Decisions taken with the user, in the order taken. Append only: a change adds a
row and marks the old one "superseded by D-n".

D-1 to D-20 are the user's answers in the interview. D-21 to D-26 are technical choices that the user saw in the
summary and accepted with the plan. D-27 to D-30 came up while the plan was written; the user accepted them by having
the plans PR opened. D-31 to D-34 are the user's answers to the findings of the PR review. D-35 to D-38 come from the planning of DU2, D-39 from its review.

| Id | Date | Area | Decision |
|---|---|---|---|
| D-1 | 2027-01-02 | Version mismatch | **For updates only, the host speaks a device's older core version.** The update messages hardly changed from v12 to v15 (audit F-31), so this needs no firmware change and reaches boards already in use. It adds a rule: the host must always be able to read the update messages of older versions. Chosen over a separate update protocol that never changes and over wired flashing at every mismatch. |
| D-2 | 2027-01-02 | Releases | Normal releases continue, and each finished part ships in the next one. Chosen over one release at the end and over a baseline release first. |
| D-3 | 2027-01-02 | STM32 boards | **Apply for USB IDs at pid.codes now, with all supported controllers in scope.** The wait never blocks the initiative: internal STM32 builds, flashing and tests use the development IDs, and only publishing STM32 firmware waits for assigned ones. Chosen over the S3 first and the STM32 boards later. |
| D-4 | 2027-01-02 | Scope | Out of scope: an update path for the ESP32-S3 aux through its main, and a Linux app beyond Ubuntu's packages. The S3 aux is flashed by cable. |
| D-5 | 2027-01-02 | Agent | **Cable flashing through the Linux agent is in scope from the start,** designed together with local flashing. Chosen over a later phase and over leaving it out. |
| D-6 | 2027-01-02 | Main channel | The newest commit of `main` that passed CI is published once a day, if it is new, and also by hand. The last 14 are kept. Chosen over every passing push and over by hand only. |
| D-7 | 2027-01-02 | App updates | On Windows the app checks at start and once a day and shows a quiet notice. Downloading and installing each wait for a click. Settings offer automatic download and no checks. Firmware always needs an explicit yes. Chosen over downloading by default and over installing on exit. |
| D-8 | 2027-01-02 | Ubuntu | The app runs apt behind Ubuntu's own password prompt. The Main channel has its own apt suite, and switching the channel changes the apt source the same way. Chosen over showing the command. Refined by D-32. |
| D-9 | 2027-01-02 | Flash tools | **Cable flashing is built into our library:** Espressif's esp-serial-flasher for the ESP32-S3 and our own STM32 DFU code on libusb. Chosen over bundling esptool and dfu-util and over a mix. |
| D-10 | 2027-01-02 | Code signing | SignPath Foundation signs release installers, each after the user's approval. Main builds stay unsigned, and work goes on unsigned until the application is accepted. Chosen over staying unsigned and over buying a certificate. |
| D-11 | 2027-01-02 | Trust | **App, CLI and agent check a signed list of versions** that holds every file's SHA-256, and refuse what doesn't match. Release and Main have separate keys. A local file can be installed after a warning. Boards don't check signatures. Chosen over signed boot, which needs new boot code and eFuses. |
| D-12 | 2027-01-02 | Hosting | Main packages are GitHub pre-releases in this repository, each with its own tag, never marked as latest. Chosen over a separate repository, which needs another credential. |
| D-13 | 2027-01-02 | GUI | **Firmware gets its own page in the side rail that works without a device.** The Device and Aux pages keep their status cards and open it for their board. App updates are a card in Settings. Chosen over adding to the existing pages. |
| D-14 | 2027-01-02 | Configuration | Before every firmware change on a readable device the app saves its configuration to a file on the PC and offers to restore it. An unreadable device gets a clear warning. Chosen over a warning only. Refined by D-33. |
| D-15 | 2027-01-02 | Mixed versions | Firmware that this app couldn't operate afterwards is refused, with the reason and what fits: a matching version, or updating the app first. The CLI has an explicit override. Chosen over allowing it with a warning. |
| D-16 | 2027-01-02 | Sessions | Phases run in cloud sessions and on this PC, with no fixed limit on how many at once. |
| D-17 | 2027-01-02 | Agent | **Cable flashing through the agent is off until the robot's owner turns it on** in the agent's configuration file. A client then also needs the lease, a disarmed device and an explicit yes. OTA stays as it is. Chosen over the lease and a confirmation alone. |
| D-18 | 2027-01-02 | USB driver | When an STM32 in DFU mode has no usable driver on Windows, the app explains it and installs WinUSB after a click and the administrator prompt. Holds if the trial in DU1 shows that a driver is needed. Chosen over instructions for a separate tool. |
| D-19 | 2027-01-02 | Bench tools | `bench_fw.py` and the HIL runner keep esptool and STM32CubeProgrammer until the new code has passed on the boards, so they check it independently. A last phase moves the plain flashing steps over. Chosen over moving early and over staying separate. |
| D-20 | 2027-01-02 | Changelog | A release has a short text for users, drafted by the release tool from the merged PRs and edited by the user. A Main build lists the PRs merged since the last one. Chosen over the PR list for both. |
| D-21 | 2027-01-02 | Versions | Builds of the Main channel are named `<next patch>-main.<count>+g<sha7>`, for example `0.3.3-main.2982+g1234567`. They sort between the last release and the next one, and fit the 31 characters of the app descriptor. Other builds keep `<base>+g<sha7>`. |
| D-22 | 2027-01-02 | Library | Finding, downloading, checking and storing live in a library without Qt, which the GUI, the CLI and the agent share. |
| D-23 | 2027-01-02 | Compatibility | Every package carries a compatibility record, and one shared check reads it. |
| D-24 | 2027-01-02 | Going back | The app keeps the installer of the version before, so a failed update can be undone. |
| D-25 | 2027-01-02 | Hardware | Checks on boards come in one phase near the end (DU12). Until then a phase defers them there. This doesn't cover changes to boot, update or safety code in the firmware, which keep their bench run in the same PR (root `CLAUDE.md`). |
| D-26 | 2027-01-02 | Setup | Folder and branch prefix `distribution`, phase prefix `DU`, phases into `main`. |
| D-27 | 2027-01-02 | Library | **The library is a new component, `host/update/`, beside libdrivelink.** The ROS plugin links libdrivelink and would otherwise take on HTTP, signature and USB dependencies that it never uses. Refines D-22. |
| D-28 | 2027-01-02 | Publishing | **A workflow of its own publishes the Main channel from the artifacts of the CI run that passed.** Nothing is built again. A job in `ci.yml` would be cancelled by the next push (audit F-20). |
| D-29 | 2027-01-02 | Packages | Symbols (ELF files) move from the firmware packages into an archive of their own. Users download less, and 14 Main builds take less space. |
| D-30 | 2027-01-02 | Phases | DU9 is split into DU9a and DU9b for its size, and the switch to assigned USB IDs is a phase of its own, DU14, because its date depends on pid.codes. |
| D-31 | 2027-01-02 | Hardware | **Exception to the bench rule for one change:** DU2 may add the DriveLink descriptor to the ESP32-S3 aux images with its bench check deferred to DU12, although aux firmware counts as safety code. It covers only this added data, and no other change to aux firmware. Chosen over making the change in DU12 and over a bench part in DU2. |
| D-32 | 2027-01-02 | Ubuntu | **Going back works on Ubuntu too.** The helper also installs a chosen version, older ones included, and adds the DriveLink source. It takes only DriveLink's own signed packages. Refines D-8 and D-24. Chosen over Windows only. |
| D-33 | 2027-01-02 | Configuration | **The backup of D-14 is a step of the shared library,** so the GUI, the CLI and AI agents all make it. The CLI has an option to skip it. Chosen over the GUI only. |
| D-34 | 2027-01-02 | Phases | DU4 and DU10 are split for their size: DU4a and DU4b, DU10a (Windows) and DU10b (Ubuntu). The format of the index moves to DU2, because DU3 and DU4a both build on it. |
| D-35 | 2027-01-02 | Index | **The index and its signature are one file.** Pages caches each address on its own, so with two files an app could get a new list with an old signature just after a publish. Changes design §5. Chosen over a detached signature with retries. |
| D-36 | 2027-01-02 | Packages | One firmware package for each image, all named `drivelink-firmware-<version>-<image>`. Chosen over one package for each controller, whose record would have to describe alternatives. |
| D-37 | 2027-01-02 | S3 aux | The S3 aux packages are built, checked and uploaded by CI, but stay out of every public channel until DU12 has checked their descriptor on a board. Chosen over attaching them from the next release. |
| D-38 | 2027-01-02 | Packages | The ROS packages get no package record: apt installs and updates them, and no part of DriveLink does. Symbol archives are attached to releases, for decoding a crash. Accepted with the plan of DU2. |
| D-39 | 2027-01-02 | Trust | **A reader remembers the spare key.** After it has accepted an index signed with a channel's spare key, it refuses that channel's current key, with a refusal of its own. The checker and the test vectors have this state, so that every reader does the same. Refines D-11. Chosen over leaving the rule to DU4a. |
