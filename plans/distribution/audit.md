# Application updates, firmware management and distribution: audit

State of the repository at `3639b055` (`main`, 2027-01-02) and of the external tools on that day.
This document reports what exists and what is missing. The questions of [§10](#10-decisions-for-the-user) are answered in
the [decisions](decisions.md), and the [design](design.md) follows from them. No code was changed and no board was used.

Labels: **verified** was read in the code, the CI API or a primary source. **Inferred** follows from verified
facts but wasn't tried. **Open** needs a trial or an answer.

## 1. In short

1. **Updating a board that already runs matching firmware is solved.** Both mains have OTA with confirm and
   rollback, and the STM32F411 aux updates through its main. The library, the CLI and the GUI share this code.
2. **Everything before and around that is missing for users.** No host program can flash a blank board, and nothing
   looks for, downloads or caches a version. The wired flashing code is in developer tools that need ESP-IDF or
   STM32CubeProgrammer.
3. **The largest design problem is the exact version match.** App, agent and device refuse each other when the core
   version differs. The last release speaks core v12 and `main` speaks v15. An app update can therefore cut a user
   off from their own board, and today's OTA can't repair it, because it uses the same version. The update messages
   themselves changed little, which opens a way out (F-31).
4. **Two of the four controllers can't be distributed today.** The H723 and the F411 use USB IDs that pid.codes
   reserves for private testing. No aux image is published either.
5. **A Main channel needs little extra building.** Each push to `main` already builds and tests the installer, the
   `.deb` packages and the S3 firmware. They end as workflow artifacts, which need a GitHub login and expire.
   Versions of `main` builds also have no order.
6. **Only the apt repository is signed.** The installer, the firmware and `SHA256SUMS` aren't.
7. **Most of the work can be tested without boards.** QEMU can start the S3 in its serial download mode. The STM32 ROM
   bootloaders have no emulator here and need a fake plus one bench session at the end.

## 2. What exists, by requirement

| Requirement | Today | State |
|---|---|---|
| 1. Application updates | The GUI shows its own version in Settings. No check, download, changelog or install | Missing |
| 2. winget | No manifest exists (searched `winget-pkgs`). The installer already fits: fixed `AppId`, per-user, Inno Setup | Missing |
| 3. Update existing firmware | OTA from a local file in the GUI and CLI | Works |
| 3. Reinstall, downgrade | OTA accepts any version for the same board. The user has to find the file | Partial |
| 3. First install, recovery | S3 only, in the browser flasher of the guide. Otherwise `tools/bench_fw.py` or vendor tools by hand | Missing in the app |
| 3. Bootloader | F411 aux through its main (`aux-recover`). H723 loader and S3 bootloader only by wire | Partial |
| 3. Discover, download, cache | None | Missing |
| 4. Controllers | S3 main published. H723, F411 aux and S3 aux built in CI, not published | Partial |
| 5. Release channel | GitHub Releases, signed apt repository | Works |
| 5. Main channel | Built and tested on each push, not published | Missing |
| 6. Compatibility | MCU and board are checked before OTA; image name warns; aux version is checked | Partial |
| 7. Authenticity | apt only. Firmware has SHA-256 for integrity, as [ota.md](../../docs/protocol/ota.md) says | Partial |
| 7. Safe states, approval | Disarmed only, one operation at a time, explicit user action, lease rules through an agent | Works for OTA |
| 8. GUI without a board | The Connect and Settings pages work; firmware actions need a connected device | Missing |
| 9. CLI and AI agents | `ota-upload`, `aux-update`, `aux-recover` with JSON output. Nothing for finding or downloading | Partial |
| 10. Tests | Broad for OTA, packages and apt. None for what is missing above | Partial |

## 3. Findings

### Compatibility

| | Finding | Evidence |
|---|---|---|
| F-1 | **Host and device need the same core version.** The device refuses any other, and the repo keeps no wire compatibility by rule. v0.3.2 has core v12 and agent v3; `main` has core v15 and agent v4 | [core.md](../../docs/protocol/core.md), [agent.md](../../docs/protocol/agent.md), root `CLAUDE.md` |
| F-2 | **The GUI ends at the mismatch.** Its card says to use matching firmware or another release, and offers no action. `reboot-to-loader` uses the same protocol, so it can't help either | [ConnectPage.qml](../../host/gui/app/ConnectPage.qml) |
| F-3 | **An update that changes the core version can't confirm itself.** The new image runs unconfirmed until a host of its version confirms it, and the next reset rolls it back. App and board must therefore change in a set order, with both app versions at hand | [ota_update.cpp](../../host/libdrivelink/src/ota_update.cpp), ota.md "Host workflow" |
| F-4 | **Boards on v0.3.2 can probably update over OTA,** if the host speaks their version (F-31). That firmware checks an upload only as an ESP32 image, has 4 MiB slots, and ota.md says that a current app runs from its older partition table. OTA keeps that table. Not tried (*inferred*) | `git show v0.3.2:docs/protocol/ota.md`, v0.3.2 `ota_idf.cpp`, ota.md "Partition table" |
| F-31 | **The update messages changed little from core v12 to v15.** Framing, operation numbers and the bodies of BEGIN, WRITE, FINISH, ABORT and CONFIRM are the same. What differs in v12: STATUS lacks `error_category`, so the fields after it sit one byte earlier. GET_INFO has a fixed 6-byte device ID and ends before MCU, board and image name. REBOOT_TO_LOADER doesn't exist. Diag is v3, and a host recognises a reboot by a diag event. A host that knows these differences can update such a board without a change to its firmware | core.md, ota.md, framing.md and `registry.yaml` at v0.3.2 and now, [session.cpp](../../host/libdrivelink/src/session.cpp) |
| F-5 | **A downgrade can drop the saved layout, and the host then confirms it automatically.** Firmware that can't read the layout's format starts with the factory layout and reports `ConfigLoadFailed`. It doesn't set `layout_invalid`, the only flag that holds back the confirm. The flag `config_loaded_from_nvs` does go from set to clear. Read in the code, not run | [persistence.cpp](../../firmware/components/core/src/persistence.cpp), [core.cpp](../../firmware/components/core/src/core.cpp), [ota_update.cpp](../../host/libdrivelink/src/ota_update.cpp) |
| F-6 | **Aux and main match by MAJOR.MINOR.PATCH only.** Two `main` builds months apart both say 0.3.2 and count as equal. The aux link has its own version, which catches a changed link but not other differences | [aux_update.cpp](../../host/libdrivelink/src/aux_update.cpp), [aux-link.md](../../docs/protocol/aux-link.md) |
| F-7 | **A remote GUI also depends on the agent's version,** and an agent upgrade doesn't restart the running agent (user decision of 2026-11-20). GUI, agent, main and aux form one set | [host/CLAUDE.md](../../host/CLAUDE.md) "Distribution" |
| F-8 | **Nothing machine-readable states compatibility.** The versions exist as constants in the code, but no package lists its core version, loader ABI or formats | [package_fw.py](../../tools/package_fw.py) (`flash_args.json`) |

The versions a compatibility check has to cover:

| Contract | Now | Who must agree |
|---|---|---|
| Core protocol | 15 | GUI, CLI, ROS, agent, main |
| Agent protocol | 4 | GUI, CLI, ROS, agent |
| Diagnostics | 4 | Host, main. The host sees a reboot by it |
| Aux link | 4 | Main, aux app, aux bootloader |
| App descriptor | 2 | Host, main, loaders |
| H723 loader boot ABI | 1 | H723 loader and app. Not in GET_INFO, so a connected host can't read it |
| Layout blob, instance blob | 3 (reads 2), 1 | Firmware and its stored settings |
| S3 partition table | 4 MB, older boards 16 MB | S3 image size and wired flashing |
| Image name | `esp32s3`, `-r8-xip`, `-r2-xip`; aux names carry bus and clock | Image, PSRAM type, bus wiring |

### Firmware installation

| | Finding | Evidence |
|---|---|---|
| F-9 | **Wired flashing exists only as developer tools.** `bench_fw.py` takes esptool 4.x from ESP-IDF, `STM32_Programmer_CLI`, the bench inventory and its locks. It builds from source and isn't made for users | [bench_fw.py](../../tools/bench_fw.py) |
| F-10 | **The browser flasher covers one case:** the generic S3 image of the last release, in a browser with Web Serial. An H723 version was a non-goal of `multi_controller` (D-61) | [guide.py](../../tools/guide.py) |
| F-11 | **The S3 merged image erases the saved settings; the separate parts keep them.** The H723 keeps its settings and its update journal in external flash, so an internal erase leaves both | `package_fw.py`, [H723 README](../../firmware/targets/stm32h723/README.md) |
| F-12 | **After a wired H723 flash, the old journal still applies.** An interrupted install or a trial can act on the new app | [fw_update README](../../firmware/components/fw_update/README.md) |
| F-13 | **The F411 needs more than its files.** An app written over DFU also needs the installed-image record in sector 2. `bench_fw.py` makes it; no package contains it | `bench_fw.py` (`f411_record`), aux_controller/D-25 |
| F-14 | **The S3 aux has no update path through its main.** It has no aux bootloader, so it is flashed by wire only | [aux-update.md](../../docs/protocol/aux-update.md) (`Unsupported`) |
| F-15 | **Linux desktop users get no device permissions.** The udev rules ship with the agent package, cover serial ports only and have no entry for STM32 DFU (`0483:df11`) | [70-drivelink.rules](../../host/agent/deploy/70-drivelink.rules) |
| F-30 | **The S3 aux images have no DriveLink descriptor.** ESP-IDF's own one gives project and version, but not the board or the bus, so a file can't show whether it is the SPI or an I2C build | [CMakeLists.txt](../../aux_controller/targets/esp32s3/CMakeLists.txt); no descriptor code under that target |
| F-16 | **Port listing already gives VID, PID and serial without opening the port,** which a board picker needs. It knows serial ports only, not DFU devices | [ports.cpp](../../host/libdrivelink/src/ports.cpp) |

### Distribution and CI

| | Finding | Evidence |
|---|---|---|
| F-17 | **The STM32 USB IDs block distribution.** H723 `1209:0010` and F411 `1209:000F` are pid.codes test IDs, which "MUST NOT be used on any device that will be redistributed, sold, or manufactured". The H723 build enforces this. The F411 build has only a comment | [pid.codes](https://pid.codes/1209/0010/), [usb_identity.h](../../aux_controller/targets/stm32f411/config/usb_identity.h), multi_controller/D-52, D-75 |
| F-18 | **CI builds the H723, F411 and S3 aux images but uploads none** | [ci.yml](../../.github/workflows/ci.yml), jobs `fw-h723`, `aux-s3` |
| F-19 | **Versions of `main` builds have no order.** They are `<last release>+g<sha>`. By SemVer, build metadata is ignored in comparisons; dpkg would sort by the hash. An updater can't tell which is newer without a date or counter | [version.py](../../tools/version.py) |
| F-20 | **A newer push cancels the CI run of the one before.** Of the last 28 finished push runs on `main`, 17 passed, 7 were cancelled and 4 failed. Main builds would have gaps, and a publishing job must not be cancelled halfway | `ci.yml` `concurrency`, GitHub API |
| F-21 | **The apt repository holds only the newest release.** Each release replaces `gh-pages`, so apt can't install an older version. Older `.deb` files stay on their GitHub release | [apt README](../../packaging/apt/README.md) |
| F-22 | **The release job changes a release after publishing it** (it adds the docs zip and rewrites `SHA256SUMS`). GitHub's immutable releases would refuse that; the setting is off. That step has also never run ([#431](https://github.com/drivelinkorg/drivelink_v2/issues/431)) | `ci.yml`, job `apt-publish` |
| F-23 | **The next release is a large step.** `main` is 2442 commits past v0.3.2 and changes the partition table, the core version and the package set | `git log v0.3.2..origin/main` |
| F-24 | **The Windows installer isn't signed,** and has no handling for downgrades or for files that a newer version removed | [drivelink.iss](../../host/gui/installer/drivelink.iss) |

### Application

| | Finding | Evidence |
|---|---|---|
| F-25 | **The GUI makes no internet requests today.** Qt Network and the Windows TLS plugin are already shipped, so downloads add no new dependency on Windows. On Linux the TLS package has to be checked | [notices.json](../../host/gui/notices/notices.json) |
| F-26 | **Settings are one INI file outside the install folder,** so an update keeps them. It has no format version, which matters for going back to an older app | [app_settings.cpp](../../host/gui/backend/app_settings.cpp), [device_models.cpp](../../host/gui/backend/device_models.cpp) |
| F-27 | **On Windows the GUI, CLI and vdev are one installation.** On Ubuntu they are separate packages, the GUI needs 26.04, and installing needs root. An app can't replace itself there without going through apt | [package_linux.py](../../tools/package_linux.py) |
| F-28 | **The GUI's OTA rules are strict and reusable:** reboot sent once, confirm only after an identity check, ARM blocked meanwhile. They live in the connected-device class, so firmware work without a device needs its own place | [connection_ota.cpp](../../host/gui/backend/connection_ota.cpp) |
| F-29 | **AI agents use the CLI's JSON output.** DriveLink has no MCP server of its own | [CLI README](../../host/cli/README.md), `.mcp.json` |

## 4. Controllers

| | ESP32-S3 main | STM32H723 main | STM32F411 aux | ESP32-S3 aux |
|---|---|---|---|---|
| Images | 3 (PSRAM variants) | Loader, app | 2 bootloaders, 3 apps (SPI, I2C 400 and 100 kHz) | 3 (SPI, I2C 400 and 100 kHz) |
| Published | Yes | No (F-17) | No (F-17) | No |
| First install | Serial ROM loader | USB ROM DFU | USB ROM DFU, plus the record (F-13) | Serial ROM loader |
| Enter it | Automatic on boards with the reset circuit, else buttons | `reboot-to-loader`, K1 for 2 s, or BOOT0 with NRST | BOOT0 with NRST | As the S3 main |
| Update | OTA, two slots | OTA through external flash | Through its main | Wire only (F-14) |
| Rollback | Yes | Yes | No. The update can resume | No |
| Update the bootloader | Wire only | DFU only | Through the main, with BOOT0 and NRST wired | Wire only |
| If interrupted | Old slot keeps running | Loader resumes | Waits in its bootloader | Flash again |
| Choosing the image | The PSRAM type decides; generic runs on all | One image | Bus and clock of its node decide | Bus and clock |

Common ground: both mains' apps and the F411's apps and bootloaders carry a DriveLink descriptor with MCU, board,
version, build ID and image name, so one code path can read such a file. The S3 aux images (F-30), the S3 bootloader
files and the H723 loader don't. The methods fall into four groups: serial ROM loader, USB DFU, OTA and update through
a main. A new controller would mostly combine these.

## 5. Distribution numbers

| Measure | Value |
|---|---|
| CI run on `main` | 10 to 17 min for 15 of the last 17 successful push runs, almost an hour for the other 2 |
| Jobs that build what a channel would publish | Installer 5.4 min, S3 firmware 2 min, H723 and F411 2 min, S3 aux 2.2 min, `.deb` 0.5 to 1 min each |
| Extra building for a Main channel | None for these packages. Publishing needs one more job |
| Installer | 20 MB |
| Linux packages, two releases and two architectures | 13 MB, and 6 MB for ROS |
| S3 firmware | About 6 MB for the one image of v0.3.2; three images now, with symbols |
| Pushes to `main` | About 8 a day at the end of December |
| `gh-pages` | 22 MB, of which apt 12.5 MB. GitHub's limit is 1 GB |
| Actions cache | 10.5 GB, at GitHub's usual 10 GB limit: new caches push out old ones |
| Artifact retention | 90 days for almost everything |

Keeping every green `main` build for a year would take roughly 100 GB (*estimate*: 5 a day at 55 MB), so the channel
needs a retention rule.

## 6. External options

Checked on 2027-01-02. The sources are in [§11](#11-sources).

### Hosting and finding versions

| Option | For | Against |
|---|---|---|
| GitHub Releases | No limit on bandwidth or total size, up to 1000 files per release, no login | The API allows 60 requests an hour per address without a login, so clients shouldn't list versions through it |
| GitHub Pages | Already used. Good for a small signed index | 1 GB and a soft limit of 100 GB a month: not for the packages |
| Workflow artifacts | Exist already | Need a login and expire |
| Immutable releases | Files and tag are locked, with a signed record of tag, commit and files | F-22 has to change first. A tag can't be moved or reused, so a single rolling `main` release isn't possible |

### Authenticity

| Option | For | Against |
|---|---|---|
| Own signed index (Ed25519) with SHA-256 per file | Works offline and on every platform, covers app and firmware. The apt key is a precedent for handling the key | Needs a crypto library and a plan for changing keys |
| GitHub attestations | No key to keep | Checking them inside a C++ app means a Sigstore implementation |
| Signed firmware checked by the board | Protects against any host | New boot code on each MCU, and eFuses on the S3. Hard to undo and contrary to open boards |

### Windows code signing

| Option | Finding |
|---|---|
| Unsigned | Smart App Control blocks unsigned apps with no exception per app, where it is on. SmartScreen warnings are likely |
| SignPath Foundation | Free for open source. The publisher shown is SignPath Foundation, **each release needs manual approval**, and a package may hold **no proprietary component**. That rules out bundling ST's programmer and doesn't suit automatic `main` builds |
| Azure Artifact Signing | Organizations in listed countries; individuals only in the USA and Canada |

### Application updater and winget

- **Windows:** WinSparkle (MIT, maintained) brings its own windows, which conflicts with the GUI's rules on dialogs. The
  existing Inno Setup installer can run silently, so an updater of our own mainly has to download, verify and start it.
- **winget** compares the version that the installer registers. An in-app update through the same installer keeps that
  correct, so both can work on one installation (*inferred*; to be tried). The public repository wants the publisher's
  own download address and a silent installer. I found no rule that demands a signature and none on development
  builds; both are **open**.
- **Linux:** apt is the updater. The app can show that a version is available and how to get it.

### Flashing

| Tool | Licence | Finding |
|---|---|---|
| esp-serial-flasher 2.2 | Apache-2.0 | C library by Espressif with S3 support over UART and USB. It has a Linux port and **no Windows port**; we would write one on our serial layer |
| esptool 5.7 | GPL-2.0 | Complete and proven. The Windows download is 65 MB, three times our installer. As a separate program only |
| dfu-util 0.11 | GPL-2.0 | Small, supports ST's DFU. On Windows the device needs the WinUSB driver |
| Own DFU client | Ours | ST documents the protocol. Needs libusb or WinUSB, and the same driver |
| STM32CubeProgrammer | ST's SLA0048 | Used on the bench. Large, proprietary, and rules out SignPath. Can be used if the user already has it |

**Open:** which driver a clean Windows 11 gives `0483:df11`. Sources contradict each other. It decides how hard the
first STM32 install is for a user, so it should be tried early on a PC without ST software.

## 7. What can be reused

| Need | Exists |
|---|---|
| OTA, aux update and recovery, with progress and cancelling | `drivelink/ota.hpp`, `drivelink/aux_update.hpp` |
| Reading and checking an image file | `describeOtaImage`, `describeAuxImage`, the descriptor in `protocol/` |
| Update dialog with steps, errors and recovery hints | [UpdateDialog.qml](../../host/gui/app/UpdateDialog.qml), shared by OTA and aux |
| File choice and background file work | `FileRequest`, `FileJobs` |
| Packages with checks of version, image and slot size | `package_fw.py`, `package_h723.py`, `package_win.py`, `package_linux.py` |
| Signing key in a protected environment, throwaway key for PRs | `packaging/apt`, [apt_repo.py](../../tools/apt_repo.py) |
| Offsets and flash order | `flash_args.json` in both firmware packages |
| Board names, MCU, memory | `hwcaps/defs/` |

The rule against duplicated code points to one place for the new logic: `libdrivelink` or a library beside it, used by
the GUI and the CLI. AI agents get it through the CLI's JSON. Whether `bench_fw.py` should use it too is a decision.

## 8. Tests

| Area | Without hardware | Gap |
|---|---|---|
| OTA on the S3 | vdev, and the real image in QEMU on each firmware PR | None found |
| OTA on the H723 | vdev, and loader and app in Renode nightly, with cuts | USB isn't modelled |
| Aux updates | vdev with simulated auxes | Real ROM bootloader |
| S3 wired flash | **Possible:** Espressif's QEMU starts in UART download mode on request | The runner doesn't use it yet |
| STM32 DFU | Nothing: the ROM isn't available to an emulator | A fake DFU device behind a seam |
| Download, index, signature, cache | Nothing yet. A local server, as the apt check has, covers bad, cut and old data | All of it |
| App update | CI installs the real installer and runs every screen, then uninstalls. Packages are upgraded in clean containers | Update from an older version, downgrade, interrupted install, winget |
| Board without a match (F-1) | vdev speaks one version | A way to answer with another version |

One test set with a table of controllers can cover the shared steps (find, download, check, refuse, report). Only
the transfer needs tests per method.

**Needs a board at the end:** first install on a blank S3, H723 and F411, each on Windows and Ubuntu; the boot buttons
and automatic reset; DFU drivers; an unplugged cable while flashing; settings kept over a wired flash. Some existing
checks overlap: `h723-loader-pairing`, `h723-install-power-cut`, `s3-r2-and-no-psram`, `f411-recovery-wired-boot0` and
`pi-apt-upgrade` in [hardware-checks](../hardware-checks/README.md).

## 9. Conflicts and risks

| | Conflict or risk | Consequence |
|---|---|---|
| R-1 | Independent channels for app and firmware against the exact version match (F-1) | On `main` the two channels fit together only while the core version is the same. Either the app restricts the choice, or a bridge is needed |
| R-2 | "Main" builds for users against a protocol that may change any day | A Main user will meet F-3 often. Both sides must be updated as a set |
| R-3 | Updating the app while a device is armed | The installer closes the GUI. The watchdog disarms the device, but an update should refuse first |
| R-4 | Automatic installation against "no unintended installation" | Automatic can mean check, download or install. Firmware always needs the explicit yes |
| R-5 | Free code signing against bundled ST tools and automatic `main` builds | Limits both choices ([§6](#6-external-options)) |
| R-6 | The signing key of the channel | Whoever has it can ship firmware to users. Main builds need it in automation, so it should differ from the release key |
| R-7 | Interrupted wired flash | The ROM loaders always remain, so no MCU is lost, but the user needs the button steps for the board |
| R-8 | Overlap with `hw_tests` (T3 and T13b are open in the STM32 flash and loader checks) | Agree file ownership before changing `bench_fw.py` or the loader |

## 10. Decisions for the user

The questions as they stood before the interview. **The answers are in [decisions.md](decisions.md)** and differ from some leanings.

| | Question | Options | Leaning |
|---|---|---|---|
| Q-1 | How does a user get past a core version mismatch? | (a) the host speaks older core versions for updates only (F-31); (b) a separate update protocol on the board that never changes; (c) wired flash only | (a). No firmware change, and it reaches boards that are already out. Later changes to the update messages must keep the host able to read the old ones, which is a new rule and needs your yes |
| Q-2 | USB IDs for H723 and F411 | (a) apply at pid.codes now; (b) leave the STM32 boards out of the first version | (a). It takes outside time, so it should start early |
| Q-3 | Windows code signing | SignPath, a paid certificate, or unsigned for now | Unsigned first, apply to SignPath for releases |
| Q-4 | What does "automatic" mean for the app? | Check only; check and download; also install on exit | Check by default, download optional, install always on a click |
| Q-5 | How often is Main published, and how long kept? | Every green push, daily, or by hand; last N or N days | The newest green commit once a day, last 14 kept |
| Q-6 | Which apps update themselves? | Windows itself and Ubuntu through apt; or a self-contained Linux package too | Windows itself, Ubuntu through apt, with a second apt suite for Main |
| Q-7 | How is DFU done on Windows? | Own client or dfu-util with a driver step, or an installed STM32CubeProgrammer | Decide after the driver trial |
| Q-8 | How is the S3 flashed? | esp-serial-flasher in the library, or esptool as a program | esp-serial-flasher |
| Q-9 | Authenticity | Signed index checked by the host; or also signed images checked by the boards | Host only |
| Q-10 | Does the S3 aux get an update path through its main? | In scope, or wire only | Wire only here |
| Q-11 | Can a robot's board be flashed by wire through the agent? | In scope, or only OTA through the agent | Only OTA |
| Q-12 | Is there a release before this initiative ends? | Your earlier rule was no release until multi-controller is done, which it now is | Your call. It decides which older versions the update has to reach |
| Q-13 | Versions of `main` builds | A commit count or date in the version | `0.3.3-main.<count>+g<sha>`, to be checked against apt, Inno Setup and winget |

**Needs a trial**, now phase DU1 (none changes the product): the DFU driver on a clean Windows 11, an S3 flash in QEMU's
download mode, v0.3.2 taking a current image over OTA (F-4), a downgrade across the layout format on vdev (F-5), and
winget upgrading an installation that the installer updated by itself.

## 11. Sources

- pid.codes: [1209/0010](https://pid.codes/1209/0010/), [1209/000F](https://pid.codes/1209/000F/),
  [how to get a PID](https://pid.codes/howto/)
- GitHub: [about releases](https://docs.github.com/en/repositories/releasing-projects-on-github/about-releases),
  [immutable releases](https://docs.github.com/en/code-security/concepts/supply-chain-security/immutable-releases),
  [Pages limits](https://docs.github.com/en/pages/getting-started-with-github-pages/github-pages-limits),
  [API rate limits](https://docs.github.com/en/rest/using-the-rest-api/rate-limits-for-the-rest-api)
- Signing: [SignPath Foundation terms](https://signpath.org/terms),
  [Artifact Signing quickstart](https://learn.microsoft.com/en-us/azure/artifact-signing/quickstart),
  [Smart App Control](https://support.microsoft.com/en-us/windows/smart-app-control-overview-285ea03d-fa88-4d56-882e-6698afdb7003)
- winget: [submitting a manifest](https://learn.microsoft.com/windows/package-manager/package/repository),
  [version mapping](https://github.com/microsoft/winget-cli/blob/master/doc/specs/%23980%20-%20Apps%20and%20Features%20entries%20version%20mapping.md)
- Flashing: [esp-serial-flasher](https://github.com/espressif/esp-serial-flasher),
  [esptool](https://github.com/espressif/esptool), [dfu-util](https://dfu-util.sourceforge.net/),
  [QEMU for the ESP32-S3](https://github.com/espressif/esp-toolchain-docs/blob/main/qemu/esp32s3/README.md),
  [STM32CubeProgrammer terms](https://www.st.com/resource/en/additional_license_terms/additional-license-terms-stm32cubeprog-v2-19-0.html)
- Updater: [WinSparkle](https://github.com/vslavik/winsparkle)
