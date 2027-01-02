# Distribution — Design

What gets built. [Decisions](decisions.md) · [Roadmap](roadmap.md) · [Status](status.md) · [Workflow](workflow.md).
The facts behind it are in the [audit](audit.md), cited as F-n. Names of files, commands and fields below are the plan;
a phase may change them in its PR, with this file.

## 1. Goal and limits

A user installs DriveLink, keeps it up to date, and installs or recovers the firmware of every supported controller
from the app, without development tools, a checkout or a GitHub login.

- **In scope:** Windows x64 and Ubuntu 24.04 and 26.04 as today (the GUI needs 26.04). All four controllers (D-3).
- **Out of scope:** updating the S3 aux through its main, other Linux packages (D-4), macOS, signed boot (D-11), a
  browser flasher for the STM32 boards.
- **Reused, not rewritten:** OTA, aux update and aux recovery in `libdrivelink`, the update dialog, the packaging
  tools, the apt repository.

## 2. Parts

| Part | Where | Does |
|---|---|---|
| Package record | `tools/`, each packaging tool | Describes a package and what it is compatible with (§4) |
| Channel index | Pages, one for each channel | The signed list of versions (§5) |
| Main publisher | `.github/workflows/main-channel.yml` | Publishes a green commit once a day (§6) |
| Update library | `host/update/` (D-27) | Index, download, cache, compatibility, plans, cable flashing (§7 to §10) |
| Update mode | `libdrivelink` | Speaks older core versions for updates (§9) |
| CLI | `host/cli/` | Every operation with JSON output, for people and AI agents (§12) |
| Agent | `host/agent/` | Cable flashing on the robot (§11) |
| GUI | `host/gui/` | Firmware page, app update card (§13, §14) |

The GUI, the CLI and the agent hold no logic for versions, compatibility or flashing of their own.

## 3. Versions

| Build | Version | Debian |
|---|---|---|
| Release | `0.3.3` | `0.3.3~ubuntu24.04` |
| Main channel | `0.3.3-main.2982+g1234567` | `0.3.3~main.2982+g1234567~ubuntu24.04` |
| Any other | `0.3.2+g1234567[.dirty]`, as today | as today |

- `<count>` is the number of commits reachable from the commit, which only grows along `main`.
- CI computes the version once for a push to `main` and hands it to every build through `DRIVELINK_VERSION_FULL`,
  which already wins over git. `version.py` and `DriveLinkVersion.cmake` learn the new form.
- The full commit stands in the package record.
- **Order:** dpkg and winget sort these forms as wanted, Inno Setup doesn't compare versions at all ([T-1](trials.md#t-1-order-of-versions)).
- **Aux match.** The device compares MAJOR.MINOR.PATCH only (F-6), and that stays. The host goes further: it offers an
  aux image from the same build as the main's, and the record's aux link version decides what is refused.

## 4. Package record

Each package has `package.json`, and the index repeats it. One JSON schema in the repo, checked by the tools and read
by the library. An unknown major schema version is refused with "update DriveLink first".

| Group | Fields |
|---|---|
| Identity | schema, kind (app, firmware), version, channel, commit, build time |
| Publishing | whether the package may go in a public channel, and the reason if not (D-37) |
| Target | role (main, aux), MCU, board IDs, image name, a description for users, needed PSRAM or bus |
| Files | name, role (app, loader, bootloader, partition table, record …), address, size, SHA-256 |
| Methods | which apply: `serial_rom`, `dfu`, `ota`, `aux_update`, `aux_recover` |
| Speaks | core, agent and aux link versions, app descriptor format |
| Needs | lowest H723 loader boot ABI, flash size and PSRAM of an S3 image |
| Stores | the layout formats it reads and the one it writes |

- The numbers come from the constants in the code. The packaging tool reads them and fails when it doesn't find
  one, as `version.py` does.
- **All controllers get packages:** the three S3 images, H723 (loader, app), F411 (each bootloader and app, with the
  installed-image record, F-13) and the S3 aux images.
- The S3 aux images get the DriveLink descriptor, so that a file shows its bus (F-30, D-31).
- Symbols are a separate archive (D-29). The ROS packages have no record (D-38).
- **The release gate for USB IDs** covers the F411 as it does the H723. Until DU14 both are built and tested, and left
  out of every public channel.

## 5. Channel index

`channels/release.json` and `channels/main.json` on Pages. Each file holds the list as text and its Ed25519 signature (D-35).

- **Content:** channel, a sequence number that only grows, the time, and for each version its records, download
  addresses, changelog and, where needed, a withdrawal with its reason.
- **ROS packages** of a version are listed beside its records (format 1.1, D-DU10b-2), because on Ubuntu they have to change with the others.
- **Downloads** come from the GitHub release. Pages holds only the index, because of its limits.
- **Keys** (D-11): one for Release and one for Main, each with an offline spare. The four public keys
  are in one file of the repo, which the library builds in. DU2 defines the file and DU3 fills it; a channel without a key isn't offered.
  An index signed with the spare key makes the app drop the first one: it remembers the spare key's ID (D-39). The user creates all keys. The private Release key is
  available only to `v*` tags, the Main key only to `main`.
- **Against replay:** the library refuses an index with a lower sequence than the one it has. It shows the
  index's age, so that a stale copy is noticed. There is no expiry date.
- **Which versions it lists.** The Release index starts with the first release that has package records and keeps all
  later ones. v0.3.2 and older aren't in it. Current firmware refuses their images over OTA, because they have no descriptor, so going back to
  them works only by cable with a local file. The Main index lists the 14 builds that are kept.
- **What a signature doesn't show:** that the code is good. It shows that our CI built it from that commit.

## 6. Publishing

**Main** (D-6, D-12, D-28). The workflow runs daily and by hand:

1. Find the newest commit of `main` whose full CI run passed. Stop if it is published, or if a workflow file has changed since: GitHub
   lets no workflow's token tag such a commit. The very first publish is started by hand.
2. Download that run's packages and check the version, records and hashes.
3. Create a draft pre-release with the tag `main.<count>`, upload, publish. The tag must not match `v*`.
4. Write and sign the index with the newest 14, rebuild the Main apt suites with the newest build, deploy Pages.
5. Only when the new index is live, delete the pre-releases that it no longer lists, with their tags. Running this step
   again does no harm.

- `ci.yml` uploads what is missing today: H723, F411 and S3 aux packages (F-18).
- **Pages has three writers** then: release, docs and Main. Reading `gh-pages`, changing one part, pushing and deploying is one
  unit, in one reusable workflow that all three call. Its concurrency group queues every run (`queue: max`) and cancels none: by default
  GitHub drops an older waiting run, which could be a release. The release does this in two jobs today.
- `docs.yml` updates `gh-pages` too. It only deployed before, so a Main publish would have put the last release's guide back.
- An index with a sequence that isn't higher is refused, so a run that worked from an old copy can't undo another.

**Withdrawal** (D-44): a workflow started by hand, from `main` for a Main build and from a `v*` tag for a release, because only these can read the keys.
It marks the version in the index and puts apt back to the newest version that isn't withdrawn. For a release the web flasher goes back
too (D-46). The index is published even when one of them can't go back.

**Release.** The job collects every file, the docs zip included, in a draft and publishes last (F-22). Release notes name
the last release as their start, so that a `main.` tag in between doesn't shorten them. `tools/release.py` drafts
the text for users (D-20, D-43) and the user edits it before the tag.

**apt** (D-8). The suites `noble-main` and `resolute-main` stand beside `noble` and `resolute`, with a signing key of
their own. Each holds its newest version only, with the ROS packages (D-45). An older one is installed from its `.deb` files. The lists are dated when they are
signed, because apt ignores one that is older than the one it has.

## 7. Update library

`host/update/`, C++23 without Qt, tested like `libdrivelink`.

| Part | Rules |
|---|---|
| HTTP | HTTPS only: WinHTTP on Windows, Ubuntu's libcurl on Linux. System proxy. Resumes a cut download, stops at the size from the index. Sends nothing that identifies the user, the device or the installed version |
| Index | Checks the signature, schema and sequence before anything reads it. Keeps the last good one for offline use |
| Cache | One folder per user, files named by SHA-256, checked again before each use, oldest removed above 1 GiB. A file appears only when complete. What the reader remembers of an index lies in another folder, so that clearing the cache is harmless |
| Local files | Read through the descriptor or the record. Marked as not from DriveLink; needs an extra yes (D-11). A descriptor has no core version, so a bare `.bin` may get a note that it is unknown (D-48) |
| Compatibility | One pure function: installed set and wanted package in, verdict out (§8) |
| Plans | The ordered steps of an operation, with what is erased and what the user has to do. The user's steps come first, and a plan with one doesn't run |
| Backup | The configuration in a file before anything is flashed, in DriveLink's data folder (D-DU4b-4). If it fails, nothing is flashed |
| Methods | One interface for all five (§10) |

- Monocypher checks Ed25519 and miniz reads zip files, both vendored (D-47). Every new dependency gets its licence checked and its notice added; libusb (LGPL, to be confirmed) is linked dynamically, as Qt is.
- A new controller needs its `hwcaps` entry, a package record and, only if it is flashed in a new way, a method. The GUI
  and CLI list what the records describe.

## 8. Compatibility

The check looks at app, agent, main, auxes, loader and stored configuration, and gives one of:

| Verdict | Example | The user sees |
|---|---|---|
| Fits | Same core version, right board | Install |
| Fits, with a note | Older layout format, other image name | What changes, backup, yes |
| Needs something first | App too old, aux needs the same build, loader too old, agent needs a restart | The steps in order, one yes for each flash |
| Refused | Other MCU or board, core version the app can't operate (D-15) | Why, and what fits |

- **Order.** App first, then the agent, the main, then its auxes. Updating the main alone would leave a device the app can't confirm (F-3).
- **The agent** goes on running its old version after an upgrade, on purpose. The plan then names the command that restarts it
  on the robot and says that the restart disarms every device. The app never restarts it.
- **Main controller and auxes** are offered as one set, because a wrong aux version blocks ARM.
- **The H723 loader** can't be read over the link. OTA tries the update, and the app holds and rolls back on an old
  loader, as today. The plan then offers DFU with loader and app. No wire change is planned for it.
- **An aux** that doesn't answer, or a file for another bus or bus clock, is found before the main is installed.
- **Another core version** (D-49). A newer one needs the app first, if the index has an app of that version for this system, and is refused
  otherwise. An older one is refused, with the newest firmware that fits.
- **The CLI's override** (D-15) lifts the refusal for the core version. Nothing lifts the one for MCU and board.

## 9. Older core versions

- `libdrivelink` gets an **update mode** for a device that answers with another core version. It allows GET_INFO, OTA,
  DISARM, REBOOT and, where the version has it, REBOOT_TO_LOADER, and nothing else. ARM, parameters and layout stay refused.
- One table holds what differs for each version, from v12 on: the layouts of STATUS and GET_INFO, the operations it has, the body of
  an OtaBackend refusal, and its diag version (F-31). A test fails when the core version is raised and the old one isn't in the table.
- A caller opts in with `SessionOptions::update_mode`. The CLI does so for every command of the list above (D-52).
- **Identity.** v12 doesn't report MCU or board. Every release with it was for the ESP32-S3 main, so the table
  supplies that, and the check of MCU and board stays as strict as ever. v12 has no REBOOT_TO_LOADER.
- v0.2.0 to v0.3.2 all speak v12, with the same update messages. v0.1.x speaks v10 and stays out (D-40).
- **Tried** in QEMU ([T-3](trials.md#t-3-v032-over-ota)): v0.3.2 takes a current image and keeps its device name, and confirm and rollback work. After
  the restart the device speaks the new version, so the host changes its codec in the middle of the update.
- **A BNO055 saved by v0.3.2** needs its bus added again after the update, and ARM is refused until then. The user is told before the update.
- **A motor, encoder or servo saved by v0.3.2** needs its hardware unit set after the update (DU5, in QEMU). The layout is invalid until
  then, so the confirm is held back. Its pins, gains and limits stay. The user is told that too.
- **The rule (D-1):** a PR that bumps the core version adds the old one to the table, with recorded frames as tests. It
  goes into `protocol/CLAUDE.md` and `docs/protocol/core.md`. Devices still refuse other versions.
- A device **newer** than the app gets "update DriveLink first", with the version that fits.
- **What holds back the automatic confirm** (D-42), after every OTA and not only in update mode:
  - an invalid layout, as today;
  - a lost layout (F-5): the new image reports `ConfigLoadFailed` (D-57), or `config_loaded_from_nvs` went from set to clear. The flag alone
    misses a layout that was saved but never loaded by a restart ([T-4](trials.md#t-4-a-dropped-layout));
  - a module that fails and ran before, compared by instance (D-56). v12 tells only the number of `running_instances`, so there a failed
    instance counts when fewer run than before the update.

  The user sees what is missing and keeps the new version or goes back.
- In update mode the configuration can't be read, so the backup of D-14 isn't possible. The user is told.
- vdev answers as an older version with `--core-version 12`, for tests in the GUI and CLI (D-53).

## 10. Cable flashing

Every method reports the same: find the target, name it, plan, run with progress, cancel, verify, and what to do after
a failure. The user picks the device and confirms. Nothing is flashed because it was plugged in.

**ESP32-S3** (`serial_rom`), main and aux:

- esp-serial-flasher with our own port for Windows and Linux. This is the only code that moves DTR and RTS; opening a
  link still never does.
- It checks the chip, flash size, PSRAM and security state, and reads the MAC as identity. A board with secure boot or flash encryption is refused
  (D-DU6-5). Without the reset circuit the app shows the button steps and waits for them (D-DU6-7).
- **A board is reset only when the user asked for it** (D-DU6-2). Identifying one that doesn't answer needs a reset.
- It writes the separate parts, so settings stay (F-11). Parts that are on the board already are skipped, the app goes first and `ota_data` last
  (D-DU6-6). A full erase is a choice of its own, with its warning.
- Without a choice it takes the image that is on the board, and the generic one for a blank board (D-DU6-3). The app suggests a PSRAM image
  only if the chip reports which PSRAM it has.
- The MD5 of each part is checked, then the app connects and compares the build ID. An S3 aux has no link for that (D-DU6-8).
- The chip's ROM loader writes, without Espressif's stub (D-DU6-1): the stub failed now and then in QEMU, the ROM loader never
  ([T-2](trials.md#t-2-s3-by-cable-in-qemu)). It raises the serial rate before it writes. A failed part is written once more.
- The library's eFuse sources stay out of our build, so that no code of ours can burn one.

**STM32H723 and STM32F411** (`dfu`):

- DfuSe over libusb. ST's ROM loader says which chip it is, not which board, so a blank board always needs its image named
  (D-DU7b-1). Only a named image makes another board of one that has firmware, also from a file (D-DU7b-7). Reading a board there resets nothing, so the plan does it without a yes (D-DU7b-4).
- **Enter DFU:** `reboot-to-loader` when the H723 answers, otherwise the steps with K1, BOOT0 and NRST.
- Only the sectors of the package are erased, and on the H723 old data behind its app (D-DU7a-12). Never a mass erase. **Never option bytes.**
- **Order,** so that an interrupted write never looks bootable, as `bench_fw.py` does it. H723: the app's first *sector*, with the vector
  table, is erased first and written last, its first 1 KB at the very end. F411: the same with the installed-image *record*, against which the
  bootloader checks the app (D-DU7a-9). A loader or bootloader that is there already isn't written again (D-DU7a-6). A cut while
  the loader or bootloader is written leaves a board that only ROM DFU reaches: the plan says so and offers to start again.
- **The chip** is checked before anything is erased, by the loader's text about the flash and the ID byte in the ROM (D-DU7a-8). An H723 whose loader is
  V9.1 is refused (D-DU7a-11).
- **The H723's update journal** in the external flash survives (F-12), and DFU can't reach it. When it holds an unfinished update, the loader may
  put that one over what was just written. That settles the journal, so DriveLink sends the board back to DFU and writes once more (D-DU7a-3).
  A cut update of the same build runs on trial, and DriveLink confirms it (D-DU7a-7).
- Verification reads back, because the ROM loader reports no error for a protected sector, starts the app and compares the build ID. The F411 is checked through its main, or by its
  USB console line.
- **Permissions** (F-15): `drivelink-cli`, which the GUI package depends on, ships udev rules for the serial ports and DFU, in a file of its own. The
  agent package adds DFU to its rules, for its own user.
- **The Windows driver** (D-18). Windows 11 has none of its own for the ROM loader ([T-6](trials.md#t-6-the-usb-driver)). With
  administrator rights the app assigns the "WinUsb Device" driver that Windows has, without a package or certificate of ours, and adds
  its interface GUID. It does the same over ST's driver of 2012, which Windows Update offers and Memory integrity blocks. With
  STM32CubeProgrammer's driver, which is WinUSB, it changes nothing. Each board needs the step once. It belongs to the
  installation that the user confirmed and is a command of its own too (D-DU7b-2); an elevated `drivelink-cli` does it for that one board (D-DU7b-6). A client clears the DFU error
  state before it reads or writes: the F411 starts in it.

**After an interruption** the ROM loaders remain. The library keeps the plan by the board's identity, until every part is checked, and
takes it up when it sees that board again. A file from the user has to be named again, and is never kept.

## 11. Through the agent

- The agent runs the same library on the robot. The client sends the package and the signed index that
  lists it, and the agent checks both itself, with the same rule on the sequence.
- **The setting** (D-17) in `agent.json` is off by default. Turned on, it takes signed packages only. A second value
  also allows local files. DU8 settles the exact form with the user.
- The agent closes the device's link for the flash, so the lease holder keeps the lease but the device shows as busy.
  Other clients see why. It goes back online afterwards, also after a failure.
- A blank board never answered, so it has no device ID, no lease and no arm state. It is addressed by its configured port or
  its DFU serial. Exclusive use of that port takes the place of the lease, and a question whether the motor supply is off takes the
  place of the disarmed check. DU8 settles this with the user.
- If the client goes away, the agent finishes the step it is in. It never stops a write halfway.
- This changes the **agent protocol** and its version. The user agreed to that with D-5; DU8 shows the messages before
  writing them. The agent also uses update mode (§9), and no longer takes a device of an older core version fully offline.

## 12. CLI

Every command takes `--json`. None asks a question, and what changes a device or the installation needs `--yes`: without it the
plan is printed and nothing changes (D-DU4b-5). The [CLI's README](../../host/cli/README.md#versions-and-firmware) has the options and codes.

| Group | Does |
|---|---|
| `versions` | Lists app and firmware versions of a channel with changelog and verdict for this device |
| `firmware find` | Lists the connected device with its auxes, boards in a loader and the ports |
| `firmware download` | Fills the cache |
| `firmware check` | Gives the verdict and the plan, changes nothing |
| `firmware install`, `firmware recover` | Runs the plan. `recover --port` is for a board on a cable or in DFU (`dfu://SERIAL`, D-DU7b-5), `install --cable` for a device that answers |
| `firmware driver` | Gives a board in DFU its Windows driver (D-DU7b-2) |
| `app check`, `app update`, `app rollback` | App updates (DU10a, DU10b) |

- **Backup** (D-33): `firmware install` saves the configuration first, like the GUI. An option skips it.
- **Version** (D-DU4b-3): the newest that fits, unless one is named, and never an older one than the device has (D-DU4b-8). An install that would block ARM because an aux has no
  package stops (D-DU4b-2).
- Progress is NDJSON with `--json`. Each failure has a fixed code and the next step in words.
- `ota-upload`, `aux-update` and `aux-recover` stay for a single file.

## 13. Firmware page

- **Place:** an item of the navigation rail above Settings, which opens without a device (D-DU9a-1).
- **Boards:** the connected device with its auxes, boards in a loader, and ports that may hold one. "Set up a new board"
  and "Recover a board" work without any.
- **Versions:** channel, list, changelog, downloaded or not, and the verdict of §8 in plain words. The page starts on the channel of
  Settings and loads the list at most once an hour by itself (D-DU9a-4, D-DU9a-6).
- **Install:** what happens, what is erased, the backup, one confirmation. Then the steps and progress in the shared
  update dialog, and at the end what was verified. The window gives its link to `host/update` for it and takes it back afterwards
  (D-DU9a-3). Without firmware for an aux the user can update the main alone (D-DU9a-5).
- **Held-back confirm** (D-42): Keep or Go back, then the way to Auto-assign all in Layout.
- **Local file** through the embedded picker (DU9c).
- The Device and Aux pages keep their status cards, and a button there opens this page for that board (D-13).
- The page follows the [GUI rules](../../host/gui/CLAUDE.md): DISARM stays reachable, no modal popups, images only while
  disarmed, an active update blocks ARM. Cable flashing has its own class without a device connection (F-28).
- The mismatch card on Connect gets a button that opens this page in update mode (F-2).
- **Backup and restore** (D-14) use the configuration export and apply that exist. A restore shows its differences
  first and is never automatic. Restoring is DU9c (D-DU9a-2).

## 14. App updates

**Windows** (D-7):

1. Check at start and once a day, show a quiet notice, download on a click, check the signature and hash. Settings offer
   automatic download and no checks.
2. Refuse while a device is armed, an update runs or another DriveLink window is open. Say that the app closes. Disconnect first.
3. Start the new setup silently. It waits for the app to end, keeps itself and the setup of the version before (D-24, D-DU10a-6), and starts
   the app again. The app closes only when the setup runs.
4. At its first start the new app says that it was updated. If it doesn't get that far, a Start menu entry and the CLI
   go back to the version before. Going back is one step.

- **No setup closes a running DriveLink** (D-DU10a-3). It stops before it changes anything, also when winget started it.
- The same installer and `AppId` serve the website, winget and the app, so there is one installation and Windows always shows the right
  version. An all-users installation asks for administrator rights.
- The installer removes files of the version before, so that an older version can be installed over a newer one.
- **winget** gets releases only, and a release opens the manifest PR. It copes with an app that updated itself
  ([T-5](trials.md#t-5-winget)). `winget upgrade --all` probably moves a Main user to a newer release, while the app's channel setting stays Main.
- **Before signing,** a setup downloaded in a browser is likely to meet the SmartScreen prompt. The website says so.
- **Signing** (D-10) needs a code signing policy on the website and an approval for each release.

**Ubuntu** (D-8, D-32, [DU10b](decisions/DU10b.md)): a small helper that runs through polkit, with two commands:

- install a version from the index, older ones included, and set the apt source to its channel. Apt doesn't go back by itself, so this also
  serves the change from Main to Release;
- set the apt source alone, also for a package installed without it.

Its only argument is a channel or a version. The app downloads and hands over the index and the packages; the helper checks signature and hashes itself, as
administrator, and takes no path and no package name from the app. The window stays open until the packages are installed and then starts itself
again. The agent isn't restarted. Going back downloads the version before again and keeps apt from the one that was left.

**Settings** keep their file. It gets a format number and a copy before the first start of another version.

**Going back or to another channel** is an ordinary installation of the chosen version. The list warns when
connected boards wouldn't fit.

## 15. Tests

| Area | How | Where |
|---|---|---|
| Record, index, versions | Unit tests, a test key made for the run | PR |
| Download and cache | Local server: cut, slow, too long, wrong hash, old index, full disk | PR |
| Compatibility | Table of cases, one list for all controllers | PR |
| Older versions | Recorded frames of each version, vdev as an older device | PR |
| S3 by cable | Espressif's QEMU in download mode, real images | PR that touches it |
| STM32 DFU | A fake ROM loader behind the USB layer, with the sectors and errors of both chips | PR |
| Agent | vdev and the fake loaders, lease lost, client gone | PR |
| GUI | Page and dialog tests on vdev and the fakes, screenshots | PR |
| App update | CI builds an installer with an older version number, updates, goes back; the same for the packages in containers | PR that touches it |
| Publishing | The workflow in dry-run with a throwaway key | PR that touches it |
| Boards | DU12 | Bench |

- **One suite for all controllers** covers find, check, refuse, cancel and report. Only the transfer has tests for each
  method.
- **Limits:** at most 3 min more on a PR's median CI time, and a Main publish under 10 min without any build.

## 16. Risks

| Risk | Answer |
|---|---|
| A bad Main build reaches users | Full CI first, withdrawal in the index, going back |
| The Main key leaks | It can't sign a Release index. The spare key replaces it |
| Wrong board chosen for a blank STM32 | Chip check, pictures and names, extra confirmation |
| Windows driver step fails | The trial in DU1 comes before the code |
| SignPath or pid.codes say no or take long | Nothing waits for them but signing and STM32 publishing |
| Updater breaks itself | Every release is installable by hand, and CI updates from an older build |
| The helper on Ubuntu runs as administrator | Fixed actions, its own check of every file, tests that it refuses the rest |
| `hw_tests` changes the same files | DU13 comes last, see [workflow](workflow.md#related-initiatives) |
