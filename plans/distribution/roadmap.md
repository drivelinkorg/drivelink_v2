# Distribution — Roadmap

[Design](design.md) · [Decisions](decisions.md) · [Status](status.md) · [Workflow](workflow.md).

One PR for each phase, at most about 4000 changed lines. The sizes below are *estimates*; a phase's own planning sizes it again
and splits it if needed. Boards are used in DU1's trials and in DU12 to DU14, unless a phase turns out to change boot,
update or safety code (D-25, with the exception D-31).

## Order

| Wave | Phases | Where |
|---|---|---|
| 1 | DU1, DU2 | DU1 this PC, DU2 cloud or PC |
| 2 | DU3, DU4a, DU5 | Cloud; the Windows download part of DU4a on this PC or in CI |
| 3 | DU4b, DU10a | DU4b cloud, DU10a this PC |
| 4 | DU6, DU7a, DU7b, DU9a, DU10b | DU6, DU7a and DU7b this PC, the others cloud or PC |
| 5 | DU8, DU11 | DU8 cloud, DU11 this PC |
| 6 | DU9b | This PC |
| 7 | DU12 | Bench PC |
| 8 | DU13 | Bench PC |
| When the IDs are assigned | DU14 | Bench PC |

- Phases of a wave can run at once, with no fixed limit (D-16). Each still waits for what it depends on.
- **Shared files:** DU6 and DU7a both add a method to `host/update/`, behind the interface of DU4b. DU9a and DU10a both touch the
  GUI's settings and shell.
- **The first publish.** DU3 is merged before the user starts it. DU9a and DU10a check that both channels are
  live before they finish.
- **Outside work that should start now:** the pid.codes request and the SignPath application ([workflow](workflow.md#what-only-the-user-does)).
- The user's request calls the audit Phase 1 and this plan Phase 2. Both are DU0 here.

## DU1 — Trials

- **Scope:** documents only; trial code is thrown away. Results go into `trials.md`, and into the design where they change it.
  - Which driver a clean Windows 11 without ST software gives `0483:df11`, for the H723 and the F411, and whether libusb can
    open it. What installing WinUSB from a program takes, signing included (D-18).
  - An S3 flash with esp-serial-flasher into Espressif's QEMU in download mode, and the same flash on Windows over a real port.
  - v0.3.2 taking a current image over OTA, in QEMU first (F-4), and which core versions the earlier releases speak.
  - On vdev, that a downgrade across a layout format drops the layout and is confirmed automatically (F-5).
  - winget with a local manifest: after the app's installer updated by itself, with a Main version installed, and what
    its rules say about unsigned installers.
  - How dpkg, Inno Setup and winget order the versions of design §3.
- **Depends on:** DU0.
- **Gate:** each question has an answer with its evidence, or the reason why it stays open and which phase handles that. The
  driver trial and the real port use bare boards: no motor or driver supply, and the [approvals](../../docs/bench.md#approvals) apply.
- **Plan:** [phase-du1.md](phase-du1.md).

## DU2 — Versions, package record, index format, packages for all controllers

- **Scope:** design §3 and §4. The Main version in `version.py`, CMake and the packaging tools. The record's
  schema, its generator and checks. Packages for the H723, the F411 and the S3 aux, the descriptor in the S3 aux
  images (D-31), symbols apart (D-29), the USB ID gate for the F411. CI uploads all of them. The format of the index, its signature and the
  file of public keys (D-34), with test vectors that DU3 and DU4a both use. About 3000 lines.
- **Depends on:** DU0.
- **Gate:** `ci:full`. A test fails when a version constant in the code and the record differ. `tools/compare_code.py` shows
  equal code for the mains and the F411. The S3 aux differs only by its descriptor; that check is deferred to DU12 as a file in
  [hardware-checks](../hardware-checks/README.md) (D-31). The release job still passes with the new packages.
- **Plan note:** the guide's flasher and download table read today's package layout. Keep them working.
- **Plan:** [phase-du2.md](phase-du2.md)

## DU3 — Signed index and Main channel

- **Scope:** design §5 and §6. The tool that writes and signs the index, the Main workflow with its dry-run, retention, the apt
  suites for Main, one reusable workflow for the three writers of Pages, the release as a draft first, the text for users in
  `tools/release.py`, withdrawing a version. The script that creates the keys, and the public keys in their file. About 2500 lines.
- **Depends on:** DU2.
- **Plan:** [phase-du3.md](phase-du3.md)
- **Gate:** a dry-run on the PR with a throwaway key: index, pre-release contents and apt tree are right, and the release and docs parts
  of Pages survive. The user creates the keys before the merge, because the public ones are part of the PR. After the merge the
  user starts the first publish by hand, and its result is added to the PR.
- **Notes from earlier phases** (DU2): the format, the rules and a checker are in
  [packaging/channels](../../packaging/channels/README.md). Sign with OpenSSL, not with `tools/ed25519.py`; a test shows that both
  give the same signature. Put `keys.json`'s values in as 64 hex digits. An asset's name on GitHub can differ from the file's,
  so take the address from the API. The records of the app lie in the artifacts beside the installer and the Debian packages.
  `package_record.py` refuses a record whose commit doesn't match the version.

## DU4 — Update library and CLI

### DU4a — Find, download, check

- **Scope:** the first part of design §7, and §8. The component `host/update/`, HTTP on both systems, signature, index, cache, zip, local
  files, compatibility. About 3500 lines.
- **Depends on:** DU2.
- **Gate:** every row of design §15 for the record, download and compatibility, on Windows and Linux, from a local server.
  `ci:full`, because the packages get new dependencies.
- **Notes from earlier phases** (DU2): run all of [vectors.json](../../packaging/channels/vectors/vectors.json), and follow the order of
  checks in its [README](../../packaging/channels/README.md#what-a-reader-does).
- **Notes from earlier phases** (DU3): a channel without an index answers 404, as Release does until the next release. A Main build that
  left the index is deleted, so a download that answers 404 means: get the index again. The addresses redirect to another host of GitHub.
- **Plan:** [phase-du4a.md](phase-du4a.md)

### DU4b — Plans, methods, backup, CLI

- **Scope:** the plans, the common interface of the methods with OTA and both aux methods behind it, the backup step (D-33), the
  CLI of design §12 without its `app` commands, which DU10a adds (D-DU10a-1). The plan step for an agent that still runs its old version. The interface that DU6 and DU7 fill.
  About 3000 lines.
- **Depends on:** DU4a.
- **Gate:** the CLI finds, downloads, checks, backs up and installs over OTA on vdev from a test index, on Windows and Linux. No command
  asks a question with `--json`.
- **Notes from earlier phases** (DU4a): use [host/update](../../host/update/README.md). The first program that links it brings
  libcurl into the Debian packages and the notices of Monocypher and miniz into both `notices.json` (D-50). Decide how the CLI gets a test index:
  the library takes other keys and plain HTTP to the own PC, but no shipped program may offer either (D-51). `assess()` gives
  the steps in their order and the methods that can work. An aux's HELLO has only MAJOR.MINOR.PATCH, so the check can't always tell its build. A download
  that fails with `Code::Server` and `http_status` 404 means that the index is old (DU3): refresh it and choose again. A channel
  without an index answers 404 too.
- **Plan:** [phase-du4b.md](phase-du4b.md)

## DU5 — Updating devices of older versions

- **Scope:** design §9. Update mode in `libdrivelink`, the table from v12 on, recorded frames, vdev as an older device,
  the rule in `protocol/CLAUDE.md` and `docs/protocol/core.md`, the CLI's `ota-upload` on an older device. Holding back the
  automatic confirm when the layout was dropped (F-5), for every OTA. About 2500 lines.
- **Depends on:** DU1.
- **Gate:** on vdev as v12 and in QEMU with the real v0.3.2 image: update, confirm, and a rollback. Everything outside update mode is
  refused, ARM first of all. A downgrade on vdev that drops the layout stays unconfirmed.
- **Notes from earlier phases** (DU1): [T-3](trials.md#t-3-v032-over-ota) has the steps that work by hand with both CLIs, in QEMU with a 16 MB flash.
  The table needs one entry, v12, for v0.2.0 to v0.3.2. No release has another layout format, so the downgrade test needs a
  stand-in: [T-4](trials.md#t-4-a-dropped-layout) used two formats, chosen by the slot (patch on the trial branch).
  **Add to the gate** (D-42): a layout that was saved but never loaded by a restart; a BNO055 and changed motor parameters saved by v0.3.2; a
  module that fails after the update and ran before; one that already failed before it.
- **Notes from earlier phases** (DU4a): lower `kOldestUpdateCore` in `host/update` to the oldest version that update mode speaks. Until then the
  compatibility check offers a device of another core version only the cable.
- **Plan:** [phase-du5.md](phase-du5.md)

## DU6 — Cable flashing of the ESP32-S3

- **Scope:** design §10 for `serial_rom`: esp-serial-flasher pinned, our port for Windows and Linux, identity, image choice,
  parts, full erase, verification, continuing after a cut. The CLI's `firmware install` and `recover` for the S3 main and aux.
- **Depends on:** DU1, DU4b.
- **Gate:** in QEMU: a blank flash, settings kept, a full erase, a cut during each part, a wrong chip. A new CI job or a part of
  `qemu-s3`, within the limit of design §15.
- **Notes from earlier phases** (DU1, [T-2](trials.md#t-2-s3-by-cable-in-qemu)): QEMU in download mode needs the emulated eFuse file, or most starts crash. Our port
  has to take TCP for QEMU. A whole image takes 21 s with the stub and 45 s with the ROM loader, so few cases should write a
  whole one. The ROM loader is the steady one there: the stub failed 1 of 20 small flashes and 1 of 3 repairs, so CI would be flaky with it. Decide what the app
  does when a part fails. QEMU can't show automatic reset. On a real S3 ([T-7](trials.md#t-7-the-s3-over-a-real-port)) automatic
  reset worked and eleven whole flashes passed; the trial port for Windows is a start for ours.
- **Notes from earlier phases** (DU2): the S3 aux images are built for 16 MB of flash, the main's for 4 MB: compare the chip's
  flash size with `needs.flash_mb`. `merged` in a record is for an erased board and covers the saved settings; the library writes the other files.
- **Notes from earlier phases** (DU4b): a cable method implements `UpdateMethod` in
  [host/update](../../host/update/README.md#use) and joins `methods()`. What `find()` returns is already in the CLI's `firmware find`.
  `Link` has only a main's endpoint, so a board without one needs a port there, and `firmware recover` takes only an aux so far. Keeping a plan after an
  interruption is still to build (D-DU4b-7). `test_update_method.cpp` runs one suite over every method.
- **Notes from earlier phases** (DU7a): `dfu` takes a board in its loader as the endpoint `dfu://SERIAL`, so `Link` stayed as it was; do the same for a
  port. The code `unverified` is for a board that was written and doesn't show its new firmware. The udev rules of `drivelink-cli` already give the
  logged-in user the CH343 and the S3's own USB port.
- **Plan:** [phase-du6.md](phase-du6.md)

## DU7 — Cable flashing of the STM32 boards

### DU7a — DFU in the update library

- **Scope:** design §10 for `dfu` in `host/update`: libusb and its packaging, DfuSe, the check of both chips, sector order, the F411 record, the H723's
  unfinished journal, verification, a fake ROM loader, udev rules in `drivelink-cli`. About 2400 lines.
- **Depends on:** DU1, DU4b.
- **Gate:** the fake ROM loader: blank board, update, wrong chip, a cut in each sector, write protection, a lost device. A test
  proves that no request can reach the option bytes. `ci:full`, because the packages change. On the bench one flash of each board (D-DU7a-4).
- **Notes from earlier phases** (DU1): read [T-6](trials.md#t-6-the-usb-driver). The F411 starts in DFU state `dfuERROR`, so clear the status first.
- **Plan:** [phase-du7a.md](phase-du7a.md)

### DU7b — Boards in DFU in plans and the CLI

- **Scope:** a board without a main's link in plans and in the CLI: choosing the board of a blank chip, entering DFU, `firmware install` and `recover`
  over DFU, keeping a plan after a cut (D-DU4b-7), the WinUSB step (D-18). About 1900 lines.
- **Depends on:** DU7a.
- **Gate:** the CLI on the fake ROM loader, on Windows and Linux: a blank board, an update, a cut and going on with the kept plan. A short run on both
  bare boards at the end, with the driver step (D-DU7b-3).
- **Notes from earlier phases** (DU1): read [T-6](trials.md#t-6-the-usb-driver) before planning the WinUSB step. ST's driver package can't be shipped with
  an open source app, and libwdi adds a root certificate to the user's PC. The WinUSB step works with Windows' own driver;
  `dfu/winusb_assign.c` on the trial branch does it (`DiInstallDevice` takes Unicode data only). A device can have ST's driver of 2012, which Memory
  integrity blocks: it then has a service and still can't be opened, so test by opening it, not by whether a driver is there.
- **Notes from earlier phases** (DU4b): the note of DU6 about `UpdateMethod` holds here too. If DU6 is merged first, its changes to `Link` and the
  kept plan are there already.
- **Notes from earlier phases** (DU7a): `Planner::ways()` in `plan.cpp` skips `Method::Dfu`, so a plan goes on sending the user to the cable. Take that out
  once a plan can name a board in DFU. `find()` gives its endpoint, `dfu://SERIAL`, and a text with the reason when the PC can't open it: no driver looks like
  "it has no driver that DriveLink can use", with an empty endpoint. `run()` sends an H723 with a normal endpoint into DFU itself. The serial comes from
  the chip's unique ID (`dfuSerial()`), so a board keeps it through DFU, and a kept plan can find it again. An H723 goes into its loader before the PC is known to open it: on a PC without
  the driver it stays there until a reset, so the plan should do the driver step first. An H723 with the loader V9.1 is refused (D-DU7a-11): say so for a blank board.
- **Notes from earlier phases** (DU6): `dfu` gets the same frame as `serial_rom`: `UpdateMethod::takes()`, `look()` and `afterFailure()`, `planBoard()` for a
  board without a link, `KeptPlans` by the board's identity, `MethodProgress::ask` for the button steps. `BoardPlanner` in `plan.cpp` chooses only among the images
  of one chip, by what `look()` found: ST's ROM loader doesn't say which board it is, so the image has to be asked for. `firmware recover --port` takes a serial
  port; a board in DFU needs another name. `Updater::run()` keeps a plan and words a failure by `Job::changes` and `Job::complete`, which `dfu` doesn't call yet,
  and `BoardPlanner` passes over `dfu`.
- **Plan:** [phase-du7b.md](phase-du7b.md)

## DU8 — Cable flashing through the agent

- **Scope:** design §11: the setting, the messages and the agent version, running the library in the agent, lease and
  busy state, blank boards, update mode through the agent, DFU in the agent's own udev rules, the CLI over the agent.
- **Depends on:** DU5, DU6, DU7b.
- **Notes from earlier phases** (DU5): `SessionOptions::update_mode` is all that a caller sets, and `DeviceInfo::update_only` says that the
  device is older. In that state diagnostics are refused as well, so the agent can't poll them. `drivelink-vdev --core-version 12` is an older
  device. A confirm is held back by `confirmOtaCandidate()`, for which the client needs `readOtaHealth()` from before the upload.
  `assess()` in `host/update` offers an older main behind an agent only the cable: lift that in `updates()` of `compatibility.cpp`.
- **Notes from earlier phases** (DU6): `Planner::ways()` refuses the cable for a device behind an agent, and `SerialRom` opens the port itself, so the agent has to
  close its session first, as `Updater::run()` does. A run takes about a minute on a board and blocks its thread. The kept plan lies in the state folder of whoever
  runs the library, so the agent has its own. `MethodProgress::ask` has to reach the client.
- **Notes from earlier phases** (DU7b): a board in DFU is named `dfu://SERIAL`, which `Updater::shown()` and `look()` take, and it has no arm state either. An H723 behind the
  agent goes into DFU over its link, so `Planner::ways()` needs the same change as for `serial_rom`. The driver step is for Windows only.
- **Gate:** the user has agreed to the messages, the setting, and what replaces lease and disarmed check for a blank board, before they are written. Agent tests with fake loaders: setting
  off, lease lost, client gone, agent stopped during a write, two devices, a package without its signed index. `ci:full`.

## DU9 — Firmware page

### DU9a — Versions and updates

- **Plan:** [phase-du9a.md](phase-du9a.md).
- **Scope:** design §13: the page, boards, channel, versions, changelog, verdicts, downloads, OTA and aux updates as a set, update mode
  from the mismatch card, the backup (D-14), the buttons on the Device and Aux pages (D-13), the hint to restart an agent. Local files and
  restoring are DU9c (D-DU9a-2).
- **Depends on:** DU3, DU4b, DU5.
- **Notes from earlier phases** (DU5): the update dialog already shows why a confirm was held back (`heldBackMessage()`). **Every robot on v0.2.0 to v0.3.2 with a motor meets it:**
  motors, encoders and servos need their hardware units, and a BNO055 its bus. So the page needs a way to complete the configuration after such an
  update, such as the planner that assigns units. For the mismatch card,
  open the session with `update_mode`; `otaOlderWarning()` has the text for the user. `DeviceModel` needs the current core, so the page
  works from `Client::info()` and `otaStatus()`.
- **Notes from earlier phases** (DU10a): `AppUpdater` shows how the GUI runs library calls: an interface that tests replace, jobs on `FileJobs`, the keys
  `update/*` in the settings file. The app's channel (`update/channel`) is the user's choice for DriveLink itself: decide whether the page shares it.
  On Ubuntu the GUI makes no request yet, so its package `drivelink` doesn't name `ca-certificates`, as `drivelink-cli` does.
- **Notes from earlier phases** (DU4b): `Updater` in [host/update](../../host/update/README.md#use) does the whole way, and the page shows `Plan::steps`, `StepResult::verified`
  and `RunFailure::next`. `run()` opens the device itself, so the app has to close its session first. `readDevice()` borrows a free
  subscription group for each aux: with all groups in use, take the aux versions that the app already has.
- **Gate:** GUI tests on vdev for both mains with auxes, and as an older device. Screenshots of every state, light and dark. The user has
  seen the page's layout before it is built.

### DU9b — New boards and recovery

- **Scope:** setting up and recovering boards by cable, on this PC and through the agent: button steps for each
  board, the driver step, erase warnings, continuing after a cut.
- **Depends on:** DU6, DU7b, DU8, DU9a.
- **Gate:** GUI tests with the fake loaders for each controller and each failure of design §10.
- **Notes from earlier phases** (DU6): `Updater::look()` resets the board, so it belongs behind a click that says so. Show `FoundBoard::text`, the kept plan from
  `Updater::kept()`, `MethodProgress::ask` while it is set, and the erase warning of the step (`Step::erases`). `host/test/fake_rom.py` stands for a board, and
  `makeMethods({.tcp = true})` lets a test use it.
- **Notes from earlier phases** (DU7b): list boards in DFU with `UpdateMethod::find()`. `look(port, false)` reads one without a reset, so it needs no click. With
  `FoundBoard::needs_driver` the plan has the step `driver`: only a confirmed `look(port, true)` or a run may ask Windows for administrator rights, through the `drivelink-cli`
  beside the app. A blank STM32 throws `no_version`, so offer the images of the index for `installed.mcu` first. `host/test/fake_dfu_board.hpp` is a board for the
  GUI's tests.

### DU9c — Local files and restoring

- **Scope:** firmware files of this PC on the Firmware page, for the main and the auxes, through the embedded picker; restoring a backup, which
  shows its differences first and is never automatic (D-14); the removal of the two old image dialogs on the Device and Aux pages.
- **Depends on:** DU9a.
- **Notes from earlier phases** (DU9a): **decide with the user how a device with a latched fault is updated** before the old image dialogs go (D-DU9a-7). They
  allow it, and the firmware refuses only while armed, but `host/update` takes every state except disarmed as armed (`readDevice()`, `check()` in
  `updater.cpp`, and the CLI, which then says "the device is armed"). A board with a lasting fault could otherwise only be updated by cable.
- **Gate:** GUI tests on vdev for both. Screenshots of the new states, light and dark.

## DU10 — App updates

### DU10a — Windows, and the shared parts

- **Scope:** design §14: the check at start and once a day, the notice, the card in Settings with automatic download and no checks, the
  settings file's format and copy, installing and going back on Windows, the CLI's `app` commands. About 3000 lines.
- **Depends on:** DU3, DU4a.
- **Plan:** [phase-du10a.md](phase-du10a.md)
- **Gate:** CI on Windows builds an installer with an older version number, updates it to the PR's build and goes back. An interrupted
  install, settings kept. `ci:full`.
- **Plan note:** v0.3.2 has no updater, so its users install the next release by hand once.
- **Notes from earlier phases** (DU1, [T-5](trials.md#t-5-winget)): the installer leaves files of a newer version behind when an older one goes over it,
  and it never compares versions. A Main user probably gets a newer release from `winget upgrade --all`.
- **Notes from earlier phases** (DU4a): `ChannelStore`, `Cache` and `assessApp()` of [host/update](../../host/update/README.md) do the finding, loading and
  checking. An installer is run from its path, not from checked bytes: hold it so that nothing can change it between the check and the start.

### DU10b — Ubuntu

- **Scope:** the polkit helper with its actions (D-8, D-32), channels, adding the source, going back. About 2500 lines.
- **Depends on:** DU10a.
- **Plan:** [phase-du10b.md](phase-du10b.md)
- **Gate:** in containers of both Ubuntu releases: update, Main to Release, an older version, adding the source. The helper refuses every other
  action, a changed file, and a package that isn't DriveLink's. `ci:full`.
- **Notes from earlier phases** (DU3): the Main suites are `noble-main` and `resolute-main`, component `main`, at the same address, signed with
  `drivelink-main-archive-keyring.asc`. They hold the ROS packages too (D-45), so a change of channel has to cover those that are installed. The index
  doesn't list them: for another version they come from the GitHub release, checked with its `SHA256SUMS`.
- **Notes from earlier phases** (DU10a): on Ubuntu the card, the check and the notice are hidden and `app update` and `app rollback` refuse
  (D-DU10a-2). The place to fill in is `host/update/src/app_setup_other.cpp`: once `readAppCopy()` finds the installed package, the GUI shows the card.
  `AppWindowMark` does nothing on Linux yet.

## DU11 — winget and code signing

- **Scope:** the manifest and its PR in the release workflow, the SignPath step with its approval, the code signing policy,
  checks of the signature in the packaging tools.
- **Depends on:** DU1, DU10a.
- **Gate:** a local manifest installs, upgrades and removes in CI. The first manifest PR to `winget-pkgs` is public, so it is
  sent after the user's yes. Signing is switched on when SignPath has accepted; the phase doesn't wait for it.
- **Notes from earlier phases** (DU1, [T-5](trials.md#t-5-winget)): with a local manifest, SmartScreen stops the unsigned installer and winget waits for a
  click, so the CI check can hang there. Limit its time, and plan how it gets past that without a signature. winget never installed
  the app completely in DU1. No rule asks for a signature. (DU3) The job `release` publishes the release last, so the manifest PR comes after it, and
  a signature has to be made before `channel_write.py collect`, which records the installer's hash. Check what `winget upgrade --all` does to an installed Main version.
- **Notes from earlier phases** (DU10a): the setup refuses with exit code 7 while DriveLink runs or has a window open (D-DU10a-3), so the manifest can name that
  code (`ExpectedReturnCodes`, `packageInUse`). A signature changes the setup that the installed copy keeps for going back: it is run from
  `{app}\setup`, and its hash isn't compared there.

## DU12 — Hardware acceptance

- **Scope:** a list of cases for the four controllers on Windows and Ubuntu, from the released GUI and CLI: blank board,
  update, downgrade, recovery, cable pulled during a flash, settings kept, automatic reset and buttons, driver step, through the agent on a
  Raspberry Pi. The driver step also on a Windows 11 PC that never had ST software (D-41 leaves that open). An ESP32-S3 on the released v0.3.2, flashed by
  cable with its 16 MB partition table, updated over OTA (so far only in QEMU). STM32 packages come from a test index as long as the public channels leave them out. Fixes go into the same PR. The deferred checks of earlier phases, and the
  [open checks](../hardware-checks/README.md) that the same runs prove.
- **Depends on:** DU8, DU9b, DU9c, DU10b.
- **Notes from earlier phases** (DU10a): also update a DriveLink for all users from a standard Windows account, with the password of another
  account at the administrator prompt. DU10a tested the prompt only from an administrator's account.
- **Notes from earlier phases** (DU10b): containers showed the password prompt only in a terminal. The one on a desktop is in
  [ubuntu-update-desktop.md](../hardware-checks/ubuntu-update-desktop.md).
- **Notes from earlier phases** (DU7a): only fake boards showed a write-protected sector, an unfinished update in the H723's journal and old data behind
  its app, and DFU ran on a board only from Windows. Add those cases. (DU7b) The file [stm32-dfu-cli.md](../hardware-checks/stm32-dfu-cli.md) has what was left open of the CLI.
- **Plan note:** when the check of the S3 aux descriptor has passed, its packages become public (D-37).
- **Notes from earlier phases** (DU4b): a main can't update an aux that speaks another aux link version (`UpdateDriver` refuses it with
  `LinkVersion`). So the first release that changes that version cuts off every aux once its main is updated. No release did so yet. Before one does,
  the plan has to send those auxes to the cable, or the main has to speak the old version for updates.
- **Notes from earlier phases** (DU6): only the bare main S3 on Windows was flashed by cable. An S3 aux, a real port on Ubuntu and a board without the reset circuit are in
  [s3-cable-flashing.md](../hardware-checks/s3-cable-flashing.md).
- **Gate:** every case passed and logged. What needs equipment that isn't there becomes a deferred check.

## DU13 — Bench tools on the new code

- **Scope:** `bench_fw.py` and the HIL runner use the library's CLI for plain flashing (D-19). What only the bench does stays:
  slots, startup tests, ST-Link, recovery records, locks.
- **Depends on:** DU12.
- **Gate:** the cases that `hil.py list --changed` selects, on both mains. Agreed with the open phases of `hw_tests` first.

## DU14 — Assigned USB IDs

- **Scope:** the IDs from pid.codes in the H723 and F411 firmware, udev rules, agent and tools. Hosts go on recognising the
  development IDs. The gate for publishing opens, and STM32 packages join both channels.
- **Depends on:** DU3, DU7b, and the IDs.
- **Gate:** the bare-board checks of both boards: they enumerate, connect, update and enter DFU, on Windows and Linux. After the merge, an
  install of each from the public Main channel.
- **Plan note:** it doesn't wait for DU13. If the IDs come before DU12, run it first, so that DU12 tests what users get.
