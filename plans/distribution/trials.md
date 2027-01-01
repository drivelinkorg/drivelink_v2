# Distribution — Trials

Results of phase DU1, run on 2027-01-02. [Plan](phase-du1.md) · [Audit](audit.md) · [Design](design.md). The programs are on the
branch `distribution-du1-trial-code` until Part 2 is done. "Current image" is the generic S3 package of CI run 53192493455
(`cdfee4c8`, core v15). "QEMU" is the pinned one of [`tools/qemu_s3.py`](../../tools/qemu_s3.py).

## Answers

| | Question | Answer |
|---|---|---|
| [T-1](#t-1-order-of-versions) | Do the versions of design §3 sort as wanted? | **Yes** in dpkg and winget. Inno Setup doesn't compare them |
| [T-2](#t-2-s3-by-cable-in-qemu) | Can esp-serial-flasher flash an S3 in QEMU? | **Yes,** with its stub and with the ROM loader. QEMU needs one extra setting |
| [T-3](#t-3-v032-over-ota) | Does v0.3.2 take a current image over OTA (F-4)? | **Yes** in QEMU: settings kept, confirm and rollback work |
| [T-3](#t-3-v032-over-ota) | Which core versions do the releases speak? | v0.1.0 and v0.1.1: v10. v0.2.0 to v0.3.2: v12 |
| [T-4](#t-4-a-dropped-layout) | Does a downgrade that drops the layout get confirmed (F-5)? | **Yes,** and then there is no way back. No release so far can cause it |
| [T-5](#t-5-winget) | Does winget cope with an app that updated itself, and with Main versions? | **Yes** |
| [T-5](#t-5-winget) | Does winget ask for a signed installer? | No rule found. Windows itself warns about our unsigned one |
| [T-6](#t-6-the-usb-driver-open) | Which driver does Windows 11 give `0483:df11`? | **Open,** Part 2 (B0). Windows has no driver of its own that names it |
| [T-6](#t-6-the-usb-driver-open) | What does installing WinUSB from a program take? | Probably no package and no certificate of ours. B1 tries it |
| [T-7](#t-7-the-s3-over-a-real-port-open) | Does the flash work on Windows over a real port? | **Open,** Part 2 (B3). The program builds |

## T-1 Order of versions

| Older | Newer | dpkg | winget 1.30 |
|---|---|---|---|
| `0.3.2` | `0.3.3-main.<n>+g…` | yes | yes |
| `0.3.3-main.999+gffffff0` | `0.3.3-main.1000+g0000000` | yes | yes |
| `0.3.3-main.<n>+g…` | `0.3.3` | yes | yes |
| `0.3.3` | `0.4.0-main.3100+g…` | yes | not tried |
| `0.3.2` | `0.3.2+g<sha>` (any other build) | yes | **no,** the other way round |

- dpkg was asked with the `~` forms and the `~ubuntu24.04` ending, as design §3 writes them.
- winget takes any text after a number as older than the number alone. So it offers 0.3.2 to somebody with a local build
  `0.3.2+g<sha>`. This touches neither channel.
- **Inno Setup installs whatever it is given,** older or newer, without a question. The comparison is ours to make. Its
  files have no Windows file version, only the text of the product version.
- All forms pass `winget validate`.

## T-2 S3 by cable, in QEMU

esp-serial-flasher 2.2.0, from a blank 4 MB flash and with the parts of the current image:

| Step | Result |
|---|---|
| Blank flash | All four parts equal to their files, MD5 checked, the image boots and answers |
| The same parts again | The saved device name is still there |
| Full erase, then the parts | Boots with the factory settings |
| Cut in the bootloader, the partition table or the app | Doesn't boot. Flashing again repairs it. One of the three second flashes with the stub timed out (reliability, below) |
| Chip, MAC, revision, flash size, security state | All read. MAC and revision are zero in QEMU |

- **The extra setting.** In download mode the ROM waits on UART0 and USB in turn. QEMU has no USB, so the ROM crashed in 16 of 20
  starts when data came. An emulated eFuse file with USB download switched off (bits 132 and 159) cures it: no crash in 20. It is
  a file for QEMU, never for a board.
- **Time** at 921600: 21 s with the stub, 45 s with the ROM loader, three at a time on this PC.
- **Reliability,** the two small parts at 921600: ROM loader 20 of 20, stub with 16 KB blocks 19 of 20.
- **Raise the rate first.** A 16 KB block takes 1.4 s at 115200, and the flash then fails with a timeout. 4 KB blocks work at 115200.
- **QEMU takes TCP** for its serial port. The library's Linux port opens only a device file, so our own port has to do both.
- **The library also holds code that burns eFuses.** The linker left it out of the trial program.
- The stub is Apache-2.0 or MIT.
- **Not shown by QEMU:** automatic reset, the USB port of the S3, real flash times.

## T-3 v0.3.2 over OTA

The released v0.3.2 package with its 16 MB partition table, in QEMU. The CLI of v0.3.2 uploads the current app, then the
current CLI takes over.

| Step | Result |
|---|---|
| Current CLI on v0.3.2 | Refused: `incompatible core protocol v12; expected v15` |
| Upload with the v0.3.2 CLI | Accepted. It restarts the board and then fails, because it can't read v15 |
| After the restart | The current image runs from slot 1, waiting for its confirm. Name and saved configuration are there |
| `ota-confirm` with the current CLI | Confirmed, and still there after another restart |
| A restart without the confirm | v0.3.2 is back, confirmed, with its settings |

So an update to another core version needs one host that speaks both, as design §9 plans. `ota.md` is the same file in
v0.2.0 to v0.3.2, so one entry for v12 covers them. Update mode starts there (D-35).

## T-4 A dropped layout

Every release and `main` write layout format 3, so no update between them drops a layout today. A patched vdev stood in: its first
slot writes a format 4 that its second slot can't read.

| | Before | After `ota-upload` |
|---|---|---|
| Device name | `KeepMe` | empty |
| Instances | 3 | 2, the factory layout |
| `config_loaded_from_nvs` | set | clear |
| `layout_invalid` | clear | clear |
| The CLI's answer | | `confirmed: true`, exit code 0 |

The device reports `ConfigLoadFailed`, and nobody looks at it. The flag that design §9 compares does change as expected. It is
also clear on a board that never saved anything, so only the change from set to clear counts.

## T-5 winget

In Windows Sandbox (Windows 11, build 26100) with winget 1.30.320, a local manifest of type `inno`, the released v0.3.2 installer, the CI
installer of `cdfee4c8`, and small installers from the real `drivelink.iss` with Main versions.

- **An app that updated itself:** the newer setup runs over the older one. Windows keeps one entry, and `winget list` shows the new version.
- **Main versions:** with `0.3.3-main.1000` installed, winget leaves it alone for 0.3.2 and for main.999, and offers main.1001 and 0.3.3. So
  **`winget upgrade --all` moves a Main user to the next release** as soon as it is out.
- **Going back:** the older setup runs over the newer version without a question. **Files that only the newer version had
  stay,** which confirms F-24.
- **Uninstall** through winget works.
- **SmartScreen stopped our unsigned installer** ("Windows protected your PC") when winget started the released v0.3.2. The other
  installers hung at the same point. winget marks a file from a local manifest as coming from the internet. By its
  [source](https://github.com/microsoft/winget-cli/blob/v1.30.320/src/AppInstallerCLICore/Workflows/DownloadFlow.cpp), a file from a trusted
  source, such as its public one, is marked as trusted instead (*read, not tried*). A download in a browser gets the
  internet mark, so users of the website should expect the prompt until releases are signed.
- **Not shown:** a complete installation by winget. SmartScreen was left on, so the setup was run directly after
  each of winget's decisions. Without the mark there was no prompt.

**Rules** of the public repository, read in its [policies](https://learn.microsoft.com/en-us/windows/package-manager/package/windows-package-manager-policies)
and [submission page](https://learn.microsoft.com/windows/package-manager/package/repository): the address must be the publisher's own release
location, over HTTPS and without a redirector. Installers are scanned for viruses and must run silently. Nothing there asks for a
signature, and nothing speaks of development builds. Only releases go there anyway (design §14).

## T-6 The USB driver (open)

What is known without a board:

- **No driver file that ships with Windows names `0483:df11`.** On this PC only ST's `stm32bootloader.inf` 1.3 does. It uses
  WinUSB, but its licence (SLA0048) forbids use under open source terms, so we can't ship it.
- **Windows Update may bring the wrong one.** The
  [Update Catalog](https://www.catalog.update.microsoft.com/Search.aspx?q=VID_0483%26PID_DF11) lists ST's "STM Device in DFU Mode" of 2009 and
  2012, some for "Windows 8.1 and later". If Windows 11 installs that, libusb can't be expected to open the board, and the app has
  to replace a driver, not just add one. This may be why the sources contradict each other.
- **A package of our own needs a signed catalogue**
  ([Microsoft](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/winusb-installation)). libwdi, which Zadig uses, signs with a
  certificate that it makes and [adds to the trusted roots](https://github.com/pbatard/libwdi/wiki/FAQ) of the PC. The app shouldn't do that.
- **The third way** is the one that Microsoft describes for Device Manager: choose the "WinUsb Device" that Windows has. A program can do the
  same with administrator rights and add the interface GUID itself. The trial program finds that driver; B1 installs it.

libusb is LGPL-2.1, as the design assumed.

## T-7 The S3 over a real port (open)

The trial port for Windows builds and reports a missing port. The rest is B3.

## Part 2

Bare boards, no motor or driver supply. Build the programs as the README of the trial branch says. Lines with *admin* go into an
administrator PowerShell of the user.

**Before B0:** `python tools/hil.py status --all`, both STM32 boards disarmed and clean. Ask the user.

**B0**
1. `pnputil /enum-drivers /class USBDevice`: note the `oem<n>.inf` whose original name is `stm32bootloader.inf`.
2. *admin* `pnputil /export-driver oem<n>.inf <folder>`. Check that the folder holds the INF and the catalogue before going on.
3. *admin* `pnputil /delete-driver oem<n>.inf /uninstall`.
4. Put the H723 in DFU mode (`reboot-to-loader`), then the F411 (BOOT0 with NRST). Wait 5 minutes each, with Windows Update on.
5. For each: `winusb_assign --show 0483 DF11` and `dfu_read`. Record description, service and problem code.

**B1**
1. *admin* `winusb_assign --assign 0483 DF11`, for each board.
2. `dfu_read`: opens the board, lists its memory, DFU state 2 (idle). If it can't open it, plug the board in again and repeat.
3. Does the second board, or the same one in another USB port, need the step again?

**B2**
1. *admin* `pnputil /add-driver <folder>\stm32bootloader.inf /install`.
2. If `--show` still names WinUsb Device: *admin* `pnputil /remove-device "<instance ID>"`, then plug the board in again.
3. `STM32_Programmer_CLI -l usb` lists both boards. Leave DFU mode, and check both as in `hil.py status --all`.

**B3,** after asking the user, because it moves EN and GPIO0:
1. `python tools/bench_fw.py normal`. Note the build ID, and save a device name.
2. `s3flash <port> --info --reset`: chip, MAC, 16 MB, no security features.
3. `s3flash <port> --reset --baud 921600` with the parts of that build's `flasher_args.json`. Time it, with the stub and with `--rom`.
4. The board answers with the same build ID and the saved name. Restore the name.

Write the answers into T-6 and T-7 and into design §10. If B1 fails, D-18 needs another decision from the user.
