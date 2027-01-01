# Distribution — Roadmap

[Design](design.md) · [Decisions](decisions.md) · [Status](status.md) · [Workflow](workflow.md).

One PR for each phase, under about 4000 changed lines (*estimate*); its own planning sizes it again and splits it if
needed. Boards are used in DU12 to DU14 only, unless a phase turns out to change boot, update or safety code (D-25).

## Order

| Wave | Phases | Where |
|---|---|---|
| 1 | DU1, DU2 | DU1 this PC, DU2 cloud or PC |
| 2 | DU3, DU4, DU5, DU6, DU7 | DU3 to DU5 cloud; DU6 and DU7 have a Windows part, so this PC |
| 3 | DU8, DU9a, DU10 | DU8 cloud; the GUI phases cloud or PC; DU10 this PC |
| 4 | DU9b, DU11 | This PC |
| 5 | DU12 | Bench PC |
| 6 | DU13 | Bench PC |
| When the IDs are assigned | DU14 | Bench PC |

- Phases of a wave can run at once, with no fixed limit (D-16). Each still waits for what it depends on.
- **Shared files:** DU4, DU6 and DU7 all work in `host/update/`. DU4 lays out the component and its interfaces in its
  first step, and DU6 and DU7 take that in once it is merged. DU9a and DU10 both touch the GUI's settings and shell.
- **Outside work that should start now:** the pid.codes request and the SignPath application ([workflow](workflow.md#what-only-the-user-does)).
- The user's request calls the audit Phase 1 and this plan Phase 2. Both are DU0 here.

## DU1 — Trials

- **Scope:** documents only; trial code is thrown away. Results go into `trials.md`, and into the design where they change it.
  - Which driver a clean Windows 11 without ST software gives `0483:df11`, for the H723 and the F411, and whether libusb can
    open it. What installing WinUSB from a program takes, signing included (D-18).
  - An S3 flash with esp-serial-flasher into Espressif's QEMU in download mode, and the same flash on Windows over a real port.
  - v0.3.2 taking a current image over OTA, in QEMU first (F-4), and which core versions the earlier releases speak.
  - What a downgrade across a layout format does to settings and flags (F-5).
  - winget with a local manifest: after the app's installer updated by itself, with a Main version installed, and what
    its rules say about unsigned installers.
  - How dpkg, Inno Setup and winget order the versions of design §3.
- **Depends on:** DU0.
- **Gate:** each question has an answer with its evidence, or the reason why it stays open and which phase handles that. The
  driver trial and the real port use bare boards: no motor or driver supply, and the [approvals](../../docs/bench.md#approvals) apply.

## DU2 — Versions, package record, packages for all controllers

- **Scope:** design §3 and §4. The Main version in `version.py`, CMake and the packaging tools. The record's
  schema, its generator and checks. Packages for the H723, the F411 and the S3 aux, the descriptor in the S3 aux
  images, symbols apart (D-29), the USB ID gate for the F411. CI uploads all of them.
- **Depends on:** DU0.
- **Gate:** `ci:full`. A test fails when a version constant in the code and the record differ. `tools/compare_code.py` shows
  equal code for the mains and the F411; the S3 aux differs only by its descriptor, or its check goes to DU12. The release job still
  passes with the new packages.
- **Plan note:** the guide's flasher and download table read today's package layout. Keep them working.

## DU3 — Signed index and Main channel

- **Scope:** design §5 and §6. The index and its signing tool, the Main workflow with its dry-run, retention, the apt
  suites for Main, one concurrency group for the three writers of Pages, the release as a draft first, the text for users in
  `tools/release.py`, withdrawing a version.
- **Depends on:** DU2.
- **Gate:** a dry-run on the PR with a throwaway key: index, pre-release contents and apt tree are right, and the release and docs parts
  of Pages survive. After the merge, the user creates the keys and starts the first publish by hand; its result is added
  to the PR.

## DU4 — Update library and CLI

- **Scope:** design §7, §8 and §12 without cable flashing. The component `host/update/`, HTTP on both systems, index,
  cache, compatibility, plans, and the existing OTA and aux methods behind the common interface. The CLI commands. The
  interfaces that DU6 and DU7 fill.
- **Depends on:** DU2.
- **Gate:** every row of design §15 for the record, download and compatibility. The CLI finds, downloads, checks and
  installs over OTA on vdev from a local server with a test index, on Windows and Linux.

## DU5 — Updating devices of older versions

- **Scope:** design §9. Update mode in `libdrivelink`, the table from v12 on, recorded frames, vdev as an older device,
  the rule in `protocol/CLAUDE.md` and `docs/protocol/core.md`, the CLI's `ota-upload` and `reboot-to-loader` on an older device.
- **Depends on:** DU1.
- **Gate:** on vdev as v12 and in QEMU with the real v0.3.2 image: update, confirm, and a rollback. Everything outside update mode is
  refused, ARM first of all.

## DU6 — Cable flashing of the ESP32-S3

- **Scope:** design §10 for `serial_rom`: esp-serial-flasher pinned, our port for Windows and Linux, identity, image choice,
  parts, full erase, verification, continuing after a cut. The CLI's `firmware install` and `recover` for the S3 main and aux.
- **Depends on:** DU1, DU4.
- **Gate:** in QEMU: a blank flash, settings kept, a full erase, a cut during each part, a wrong chip. A new CI job or a part of
  `qemu-s3`, within the limit of design §15.

## DU7 — Cable flashing of the STM32 boards

- **Scope:** design §10 for `dfu`: libusb, DfuSe, both chips, entering DFU, sector order, the F411 record, the H723's unfinished
  journal, the WinUSB step (D-18), udev rules for the desktop packages.
- **Depends on:** DU1, DU2, DU4.
- **Gate:** the fake ROM loader: blank board, update, wrong chip, a cut in each sector, write protection, a lost device. A test
  proves that no request can reach the option bytes.

## DU8 — Cable flashing through the agent

- **Scope:** design §11: the setting, the messages and the agent version, running the library in the agent, lease and
  busy state, blank boards, update mode through the agent, the CLI over the agent.
- **Depends on:** DU5, DU6, DU7.
- **Gate:** the user has agreed to the messages and the setting before they are written. Agent tests with fake loaders: setting
  off, lease lost, client gone, agent stopped during a write, two devices.
- **Plan note:** the service runs as its own user and needs the udev rules of DU7.

## DU9 — Firmware page

### DU9a — Versions and updates

- **Scope:** design §13: the page, boards, channel, versions, changelog, verdicts, downloads, local files, OTA and aux updates as a set, update mode
  from the mismatch card, backup and restore (D-14).
- **Depends on:** DU3, DU4, DU5.
- **Gate:** GUI tests on vdev for both mains with auxes, and as an older device. Screenshots of every state, light and dark. The user has
  seen the page's layout before it is built.

### DU9b — New boards and recovery

- **Scope:** setting up and recovering boards by cable, on this PC and through the agent: button steps for each
  board, the driver step, erase warnings, continuing after a cut.
- **Depends on:** DU6, DU7, DU8, DU9a.
- **Gate:** GUI tests with the fake loaders for each controller and each failure of design §10.

## DU10 — App updates

- **Scope:** design §14 without winget and signing: the check, the notice, the card in Settings, installing and going back on
  Windows, the polkit helper and channels on Ubuntu, the settings file's format and copy.
- **Depends on:** DU3, DU4.
- **Gate:** CI on Windows: the last release updates to the PR's build and back, an interrupted install, settings kept. In Ubuntu
  containers the same with apt, and the helper refuses every other action.
- **Plan note:** v0.3.2 has no updater, so its users install the next release by hand once.

## DU11 — winget and code signing

- **Scope:** the manifest and its PR in the release workflow, the SignPath step with its approval, the code signing policy,
  checks of the signature in the packaging tools.
- **Depends on:** DU1, DU10.
- **Gate:** a local manifest installs, upgrades and removes in CI. The first manifest PR to `winget-pkgs` is public, so it is
  sent after the user's yes. Signing is switched on when SignPath has accepted; the phase doesn't wait for it.

## DU12 — Hardware acceptance

- **Scope:** a list of cases for the four controllers on Windows and Ubuntu, from the released GUI and CLI: blank board,
  update, downgrade, recovery, cable pulled during a flash, settings kept, automatic reset and buttons, driver step, through the agent on a
  Raspberry Pi. Fixes go into the same PR. The deferred checks of earlier phases, and the
  [open checks](../hardware-checks/README.md) that the same runs prove.
- **Depends on:** DU8, DU9b, DU10.
- **Gate:** every case passed and logged. What needs equipment that isn't there becomes a deferred check.

## DU13 — Bench tools on the new code

- **Scope:** `bench_fw.py` and the HIL runner use the library's CLI for plain flashing (D-19). What only the bench does stays:
  slots, startup tests, ST-Link, recovery records, locks.
- **Depends on:** DU12.
- **Gate:** the cases that `hil.py list --changed` selects, on both mains. Agreed with the open phases of `hw_tests` first.

## DU14 — Assigned USB IDs

- **Scope:** the IDs from pid.codes in the H723 and F411 firmware, udev rules, agent and tools. Hosts go on recognising the
  development IDs. The gate for publishing opens, and STM32 packages join both channels.
- **Depends on:** DU3, DU7, and the IDs.
- **Gate:** the bare-board checks of both boards: they enumerate, connect, update and enter DFU, on Windows and Linux.
- **Plan note:** it doesn't wait for DU13. If the IDs come before DU12, run it first, so that DU12 tests what users get.
