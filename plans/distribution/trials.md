# Distribution — Trials

Results of phase DU1, run on 2027-01-02. [Plan](phase-du1.md) · [Audit](audit.md) · [Design](design.md). The programs are on the
branch `distribution-du1-trial-code` until DU5 and DU6 have merged. The dpkg, Inno Setup and `winget validate` checks were single commands. "Current image" is the generic S3 package of CI run 53192493455
(`cdfee4c8`, core v15). "QEMU" is the pinned one of [`tools/qemu_s3.py`](../../tools/qemu_s3.py).

## Answers

| | Question | Answer |
|---|---|---|
| [T-1](#t-1-order-of-versions) | Do the versions of design §3 sort as wanted? | **Yes** in dpkg and winget. Inno Setup doesn't compare them |
| [T-2](#t-2-s3-by-cable-in-qemu) | Can esp-serial-flasher flash an S3 in QEMU? | **Yes,** with its stub and with the ROM loader. QEMU needs one extra setting |
| [T-3](#t-3-v032-over-ota) | Does v0.3.2 take a current image over OTA (F-4)? | **Yes** in QEMU: device name kept, confirm and rollback work. A saved BNO055 loses its wiring |
| [T-3](#t-3-v032-over-ota) | Which core versions do the releases speak? | v0.1.0 and v0.1.1: v10. v0.2.0 to v0.3.2: v12 |
| [T-4](#t-4-a-dropped-layout) | Does a downgrade that drops the layout get confirmed (F-5)? | **Yes,** and then there is no way back. No release so far can cause it |
| [T-5](#t-5-winget) | Does winget cope with an app that updated itself, and with Main versions? | **Yes** |
| [T-5](#t-5-winget) | Does winget ask for a signed installer? | No rule found. Windows itself warns about our unsigned one |
| [T-6](#t-6-the-usb-driver) | Which driver does Windows 11 give `0483:df11`? | **None.** Windows Update offers ST's of 2012 as optional, which Memory integrity blocks |
| [T-6](#t-6-the-usb-driver) | What does installing WinUSB from a program take? | Administrator rights. **No package and no certificate,** also over the 2012 driver |
| [T-7](#t-7-the-s3-over-a-real-port) | Does the flash work on Windows over a real port? | **Yes.** 10 of 10 with the stub and 1 of 1 with the ROM loader |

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
| Cut in the bootloader after 4 KB, in the app after 256 KB, or with the partition table only erased | Doesn't boot. Flashing again repairs it |
| Cut in the partition table after 1 KB, or in `ota_data` after 4 KB | Still boots: what matters was written. Flashing again works |
| Chip, MAC, revision, flash size, security state | All read. MAC and revision are zero in QEMU |

- **The extra setting.** In download mode the ROM waits on UART0 and USB in turn. QEMU has no USB, so the ROM crashed in 18 of 20
  starts when data came. An emulated eFuse file with USB download switched off (bits 132 and 159) cures it: no crash in 20. It is
  a file for QEMU, never for a board: 1024 bytes of zeros, with byte 16 set to `0x10` and byte 19 to `0x80`. The arguments beside those of
  `tools/qemu_s3.py`:

  ```
  -global driver=esp32s3.gpio,property=strap_mode,value=0x00
  -drive file=<efuse file>,if=none,format=raw,id=efuse
  -global driver=nvram.esp32s3.efuse,property=drive,value=efuse
  ```

- **Time** at 921600: 21 s with the stub, 45 s with the ROM loader, three at a time on this PC.
- **Reliability** at 921600: the ROM loader never failed, in 20 flashes of two small parts and in every whole image. **The stub with 16 KB blocks
  failed 1 of 20 small flashes, and 1 of 3 repairs after a cut,** although the library tries each block three times. Whether that
  comes from QEMU isn't known.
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
| After the restart | The current image runs from slot 1, waiting for its confirm. The saved device name is there |
| `ota-confirm` with the current CLI | Confirmed, and still there after another restart |
| A restart without the confirm | v0.3.2 is back, confirmed, with the name |

**Only the device name was saved, on the factory layout.** Modules are another matter: **a BNO055 saved by v0.3.2 fails to start on the
current firmware.** Its pins moved from the IMU to a `bus.i2c` instance of their own. The native test "IMU saved before the shared bus
can be repaired in place" shows it: the calibration stays, the IMU fails, and ARM is refused until the bus is added. `layout_invalid` stays clear and
`config_loaded_from_nvs` stays set, so the host confirms such an update today. Design §9 holds it back (D-42). Changed motor
parameters weren't tried; that is for DU5.

So an update to another core version needs one host that speaks both, as design §9 plans. `ota.md` is the same file in
v0.2.0 to v0.3.2, so one entry for v12 covers them. Update mode starts there (D-40).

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

The device reports `ConfigLoadFailed`, and nobody looks at it. That is the sign to use: it isn't reported on a board that never saved.
The flag `config_loaded_from_nvs` alone isn't enough. The firmware sets it only at boot, so after a first SAVE without a restart it is clear
before the update and after it. The trial restarted between the two and didn't show this; it was read in `core.cpp`.

## T-5 winget

In Windows Sandbox (Windows 11, build 26100) with winget 1.30.320, a local manifest of type `inno`, the released v0.3.2 installer, the CI
installer of `cdfee4c8`, and small installers from the real `drivelink.iss` with Main versions.

- **An app that updated itself:** the newer setup runs over the older one. Windows keeps one entry, and `winget list` shows the new version.
- **Main versions:** with `0.3.3-main.1000` installed, winget leaves it alone for 0.3.2 and for main.999, and offers main.1001 and 0.3.3. So
  `winget upgrade --all` probably moves a Main user to the next release once it is out (*inferred*: each version was
  offered by its manifest, not by a source).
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

## T-6 The USB driver

Windows 11 Pro 26H2, build 26300.10253, the development PC with ST's DFU package removed (D-41), Windows Update on, Memory integrity on.
H723 (WeAct) and F411 (Black Pill) in their ROM DFU, libusb 1.0.30.

**What Windows gives `0483:df11` by itself:** no driver.

| Board | Windows shows | libusb |
|---|---|---|
| H723, 5 minutes | "DFU in FS Mode", problem code 28 | finds no device |
| F411, 4 minutes (cut short) | "STM32  BOOTLOADER", problem code 28 | finds no device |

- **Windows Update installs nothing,** but offers ST's "STM Device in DFU Mode" of July 2012 as an **optional** driver update. The
  [Update Catalog](https://www.catalog.update.microsoft.com/Search.aspx?q=VID_0483%26PID_DF11) has it, and one of 2009.
- **That driver can't be used.** It was installed from its Catalog cab (signed by Microsoft), because a Windows update was installing at
  the time. It is ST's kernel driver `STTub30.sys`, not WinUSB. With Memory integrity on, Windows refuses to load it ("A driver cannot
  load on this device", problem code 39, Code Integrity event 3111). The device then has a driver that doesn't work, and libusb finds
  nothing. *With Memory integrity off it wasn't tried:* it would load as `STTub30`, which libusb can't be expected to use.

**Windows' own "WinUsb Device", assigned by a program** with administrator rights (`SetupDi` calls and `DiInstallDevice` with the node
of `winusb.inf` for `USB\MS_COMP_WINUSB`): **it works,** with no package and no certificate of ours and no restart.

| Case | Result |
|---|---|
| H723 with the 2012 driver | Replaced. libusb opens it, lists "Internal Flash" and "Option Bytes", DFU state 2 (idle) |
| The same board in another USB port | Keeps WinUSB, no second step |
| F411 with no driver | Assigned. libusb opens it and lists four areas. It still needs its own step: the H723's doesn't carry over |

- **`DiInstallDevice` takes Unicode data only.** With `SP_DRVINFO_DATA_A` it fails with `0x57`, "Setting selected driver failed". The
  trial program did that at first and is fixed on the trial branch.
- **The F411 reports DFU state 10** (`dfuERROR`, status 10) on the first and second read. The H723 reports 2. DFU allows only status
  requests and "clear status" there, so the client clears the status before anything else. The trial program only reads and left it.
- **ST's package, put back, wins again** over the assigned driver, on the board that was connected and on the one plugged in afterwards.
  Its driver is WinUSB too, and libusb opens the H723 with it. So a PC with STM32CubeProgrammer needs no step.
- **Not shown:** a PC that never had ST's software (D-41: DU12), a standard user's view of the prompt, and Windows 10.

**A package of our own** stays ruled out. It needs a signed catalogue
([Microsoft](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/winusb-installation)), and libwdi, which Zadig uses,
signs with a certificate that it [adds to the trusted roots](https://github.com/pbatard/libwdi/wiki/FAQ). ST's `stm32bootloader.inf`
can't be shipped: its licence (SLA0048) forbids use under open source terms. libusb is LGPL-2.1, as the design assumed.

## T-7 The S3 over a real port

esp-serial-flasher 2.2.0 with the trial port for Windows, on the bench's main S3 (revision 0.2, 16 MB) over the CH343 on UART0, with the
parts of the generic package of `cdfee4c8` (app 497 KB) at 921600. The board ran another build before.

| Step | Result |
|---|---|
| Identity before writing | ESP32-S3, the MAC is the board's device ID, 16 MB, no security features |
| Stub, 16 KB blocks | **10 of 10** passed, each 8.3 to 8.5 s in all, the app 6.5 s |
| ROM loader | 1 of 1 passed, 12.5 s in all, the app 11.3 s |
| Afterwards | The board answers with the package's build ID and the saved device name |

- **Automatic reset** into the loader and back worked in every run, through DTR and RTS.
- **QEMU's stub failures didn't show.** Ten runs can't rule out its rate of 1 in 20: at that rate, ten clean runs happen six times in
  ten.

## Part 2

Run on 2027-01-02; T-6 and T-7 hold the results. What differed from the steps below:

- The H723's B1 assignment ran before the F411's B0, so that it also tried replacing the 2012 driver.
- The 2012 driver came from its Catalog cab with `pnputil /add-driver`, not through Windows Update.
- The F411 was watched for 4 minutes, not 5.
- Step 3 of B2 needed no `remove-device`: Windows went back to ST's driver by itself. The 2012 driver left an empty service `STTub30`
  behind, which `sc delete STTub30` removes.

Bare boards, no motor or driver supply. Build the programs as the README of the trial branch says. Lines with *admin* go into an
administrator PowerShell of the user. `<folder>` is an empty folder outside the repository.

**Before B0 and before B3**
1. `python tools/hil.py status --all`: the boards are disarmed and clean, and no recovery is pending.
2. `python tools/hil.py lock` and `python tools/hil.py lock h723`: nobody holds a board. The trial programs take no lock, so no other bench
   session may run until Part 2 is over.
3. Ask the user.

**B0**
1. `pnputil /enum-drivers > <folder>\before.txt`. Note the `oem<n>.inf` whose original name is `stm32bootloader.inf`, and the Windows build.
2. *admin* `pnputil /export-driver oem<n>.inf <folder>`. Go on only if the folder holds the INF and its catalogue. STM32CubeProgrammer
   has a second copy below its `Drivers\DFU_Driver` folder.
3. *admin* `pnputil /delete-driver oem<n>.inf /uninstall`.
4. Put the H723 in DFU mode (`reboot-to-loader`) and wait 5 minutes with Windows Update on. Then look in Windows Update: "Check for updates" and the
   optional driver updates. The user decides whether to install one that is offered.
5. `winusb_assign --show 0483 DF11` and `dfu_read`. Record description, service and problem code. Unplug the H723.
6. Steps 4 and 5 with the F411 (BOOT0 with NRST).

**B1,** with one board connected at a time
1. H723 in DFU mode: *admin* `winusb_assign --assign 0483 DF11`. It takes every `0483:df11` that is connected.
2. `dfu_read` opens the board, lists its memory and shows DFU state 2 (idle). If it can't open it, plug the board in again, **enter DFU mode
   again** (a board that loses power starts its app) and repeat.
3. The same board in another USB port, in DFU mode: `--show` before anything else. Does it need the step again?
4. Unplug it. F411 in DFU mode: `--show` first as well, then steps 1 and 2.

**B2**
1. *admin* `pnputil /add-driver <folder>\stm32bootloader.inf /install`.
2. Compare `pnputil /enum-drivers` with `before.txt`. *admin* `pnputil /delete-driver oem<m>.inf /uninstall` for each package for this
   device that is new, such as an old "STM Device in DFU Mode". Leave every other package alone.
3. Each board in DFU mode: if `--show` still names WinUsb Device, *admin* `pnputil /remove-device "<instance ID>"`, plug it in again and enter DFU
   mode again.
4. Both boards in DFU mode: `STM32_Programmer_CLI -l usb` lists both. Then restart them and compare with the first `hil.py status --all`.

**B3,** which moves EN and GPIO0
1. `python tools/bench_fw.py normal`, save a device name, and note the build ID.
2. `s3flash <port> --info --reset`. **The MAC must be the `device_id` of the main in the inventory,** because the program takes any ESP32-S3, also
   the aux. Chip ESP32-S3, 16 MB, no security features.
3. `s3flash <port> --reset --baud 921600` with the parts of **another build**: the generic package of a CI run of `main`. Time it, ten times with the stub and
   once with `--rom`, and count failures.
4. The board answers with the build ID of that package and the saved name.
5. `python tools/bench_fw.py normal`, the old name back, and `hil.py status --all`. **The same after any failure:** the program stops
   without a reset and can leave the board in its loader or half written.

Write the answers into T-6 and T-7 and into design §10. If B1 fails, D-18 needs another decision from the user.
