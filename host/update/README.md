# Update library

`drivelink_update` finds the versions of DriveLink, downloads them, checks them, says whether they fit a device and installs them. It is a
C++23 library without Qt on top of [libdrivelink](../libdrivelink/README.md), which doesn't know it: the ROS plugin gets none of its HTTP
or signature code (distribution/D-27). [drivelink-cli](../cli/README.md#versions-and-firmware) and the
[GUI](../gui/README.md#firmware-page) use it for devices, and both update themselves with it.

The formats it reads are in [packaging/channels](../../packaging/channels/README.md). The schemas and the public keys there are built
into it.

## Use

The headers are in `include/drivelink/update/`, the namespace is `drivelink::update`.

| Header | What |
|---|---|
| `version.hpp` | Channels, and the order of full versions |
| `record.hpp` | The package record: `parseRecord(json)` |
| `index.hpp` | The signed index: `readIndex(file, channel, keys, memory)`, `builtInKeys()` |
| `channel.hpp` | `ChannelStore`: `refresh()` gets the newest index and keeps it, `last()` has the last good one without a network |
| `http.hpp` | `httpGet()`: a file over HTTPS |
| `cache.hpp` | `Cache`: `fetch()` downloads a file once, `read()` gives its checked bytes. `userFolders()` |
| `package.hpp` | `openPackage()` for a firmware package's zip, `openImage()` for a single `.bin` |
| `compatibility.hpp` | `assess()` and `assessApp()`: what is installed and what is wanted in, a verdict with its reasons out |
| `app_update.hpp` | Updates of DriveLink itself: `newestApp()`, `AppCopy`, `AppInstaller` ([below](#updates-of-drivelink-itself)) |
| `device.hpp` | `readDevice()`: the main, its auxes and the agent between, as they are now |
| `plan.hpp` | `makePlan()`: the ordered steps from what is installed to what is wanted. `planBoard()`: the same for a board on a cable, without a link. Pure |
| `kept_plan.hpp` | `KeptPlans`: what was being installed on a board when it was cut, by the board's MAC or DFU serial |
| `method.hpp` | `UpdateMethod`: one way to get firmware onto a controller. `methods()` lists those of this build |
| `dfu.hpp` | STM32 boards in the USB loader of their ROM: `usbDfuBus()` lists and opens them, `dfuSerial()` names a board by its unique ID, `assignDfuDriver()` gives one its driver on Windows |
| `backup.hpp` | The configuration of a device in a file, before its firmware changes |
| `updater.hpp` | `Updater`: the whole way, `list()`, `plan()`, `load()` and `run()` |
| `error.hpp` | `UpdateError`, whose code has a fixed name, and `nextStep()` for it in words |

```cpp
const Updater updater(ownApp(DRIVELINK_VERSION));
const auto listing = updater.list(Channel::Main); // listing.offline says why it is the kept list
Device device;
{
    Session session(endpoint, options); // options.update_mode takes an older device too
    Client client(session);
    device = readDevice(client);
}
const auto plan = updater.plan(device, {}, &listing.index); // {}: the newest version that fits
if (!plan.refused() && !plan.usersStep()) {                 // show plan.steps, and ask
    const auto firmware = updater.load(plan, {});
    const auto result = updater.run(plan, firmware, {endpoint, options}, {}); // opens the device itself
}
```

- **A plan** has the user's steps first (update the app, restart the agent, ...). With one of them it can't run. Then come the download, the
  backup and one installation for each controller, the main before its auxes. `run()` reads the device again and stops when it
  isn't the one of the plan or is armed.
- **The newest version** is never older than the device's, unless that one was withdrawn.
- **A failure** ends the run. The result has what was done before it, the backup and the next step for the user.
- **Auxes.** An aux's version is a signal of its `link.aux` instance, so `readDevice()` borrows a free subscription group for each aux and
  gives it back; without a free one it fails with `no_group`. The main keeps what an aux said after the aux is gone, so the time since
  its last reply decides whether it answers. HELLO has only the numbers of a version, so a build of Main installs every aux again.
- **A board on a cable** that doesn't answer has a port instead of a `Device`. `look(port)` says what it is, for which it resets an ESP32-S3, `planBoard()` makes its
  plan, and `load()` and `run()` are the same. Without a `FoundBoard` the plan has the step `look` and may say less. `shown(port)` is a board in
  DFU as the PC lists it, without its image.
- **A new method** implements `UpdateMethod` and joins `methods()`. The plan then uses it instead of sending the user to the cable, and the suite
  in `test_update_method.cpp` covers it.

- **Threads.** Every call blocks, so make it on a thread of its own. The classes keep no state between calls, and several
  programs can use the same folders at once. A `CancelCheck` is asked at least about once a second.
- **Errors** are `UpdateError`. `codeName(error.code)` is stable: `network`, `wrong_file`, `signature`, ...

## Rules

- **Nothing is used before it is checked.** A list only after its signature, a file only after its size and SHA-256. A cached file is
  hashed again before each use. `Cache::read()` hashes the very bytes that it returns, so use them, not the path, for firmware.
- **Downloads** use HTTPS only, also after a redirect, with the system's proxy: on Windows the one of the system settings, on Linux the
  variables `https_proxy` and `no_proxy`. The request names DriveLink without a version and carries no cookie.
  Plain HTTP works only to this PC, with an option that no shipped program sets (distribution/D-51).
- **A cut download** goes on where it stopped, also in a later call. It ends when an attempt gets no further, four times
  in a row.
- **What a reader remembers,** the last sequence and a spare key that it saw, lies with the index in the `state` folder. Without it an old
  index would pass as new. A damaged state file counts as none, and one that can't be read is an error. The `cache` folder can be
  deleted at any time. A file in it is named by its hash, and a setup keeps its `.exe`: Inno Setup refuses to start again as
  administrator from any other name.
- **No option lifts a check,** except `allow_core_mismatch` for another core version (distribution/D-15).

## Updates of DriveLink itself

On Windows the [setup](../gui/installer/README.md) does the work; its README has the handover. On Ubuntu a [helper](#on-ubuntu) does.

- **`newestApp(index, installed, packages)`** is the version to offer. It passes over withdrawn versions and packages that don't fit. An older version
  comes up only from another channel than the installed version's, because the user chose that channel. On Ubuntu `packages` names the installed ones, and a version that lacks one of them isn't offered.
- **`ownAppCopy()`** describes the installation that this program belongs to. It is empty for a build folder, which can't update itself.
- **`AppInstaller`** downloads an offer (`fetch()`) and installs it (`install()`), or goes back to the version before (`goBack()`). On Windows the
  setup runs when they return, and the caller has a minute to end. On Ubuntu (`AppRun::done`) the packages are installed, and the caller starts
  itself again. When it throws, the caller goes on. `takeResult()` tells the next start once whether the update was done.
- **`AppWindowMark`** is held by each window of the app. No Windows setup replaces files while one exists. On Ubuntu a running program keeps its
  files, so other windows are in nobody's way.

### On Ubuntu

The app downloads, and `/usr/libexec/drivelink-update-helper` checks and installs as administrator (distribution/D-DU10b-1). Package
`drivelink-cli` has it, with the [polkit actions](../cli/deploy/io.github.drivelinkorg.drivelink.policy) for its two commands. polkit asks for the
password of an administrator each time, in the desktop's window. A command in a terminal asks there, also on a desktop (`Source::terminal`). The library starts polkit's `pkttyagent` for it,
because pkexec's own prompt refuses every password where there is no desktop. With `sudo` nothing is asked.

| Command | What |
|---|---|
| `install VERSION` | Takes the index and the packages over its standard input, checks the signature and every hash, and lets apt install them |
| `source release\|main` | Sets only DriveLink's apt source and its key |

- **The app isn't trusted.** The helper takes no path, address or package name from it. Which packages are wanted follows from the installed ones, and their
  names, sizes and hashes from the signed index, the [ROS packages](../../packaging/channels/README.md) included. It clears its
  environment, and links no HTTP and no USB code. What it receives lies in a folder of root's.
- **All of DriveLink's packages change together,** in one run of apt that may go to an older version, but remove nothing.
- **The apt source** becomes the one of the version's channel (distribution/D-DU10b-4), so that the next `apt upgrade` doesn't undo the
  choice. It is `/etc/apt/sources.list.d/drivelink.sources`. If another file has the source too, or this one has something else in it, the
  helper refuses and names the file (`apt_source`).
- **Going back** is one step. The package's `postinst` records the version before at every upgrade, also at one by apt (distribution/D-DU10b-5). The app downloads that
  version again. An apt preference keeps exactly the version that was left from coming back (distribution/D-DU10b-3), and the next installation removes it.
- **If apt fails** before it installed anything, the source and the preference are as before. `/var/lib/drivelink/update/apt.log` has what apt said.
- **It can be cancelled** until the helper has everything. From then on it goes to its end, also when the app is gone. Only the end of the user's last
  session can stop apt halfway, because systemd then ends what ran in it. `sudo apt --fix-broken install` repairs that.
- **One run at a time.** The helper never waits for a lock, and only root can open its locks.
- **The agent isn't restarted,** because that disarms every device (distribution/D-DU10b-6). `AppRun::restart_agent` says that it still runs the version before. The
  agent's package also keeps [needrestart](../agent/README.md) from doing it.
- **`drivelink-update-helper-test`** is the same program with the keys in `/etc/drivelink-update-test/`. It is never packaged.

`debian.cpp` has the names, versions and files that both sides know, `system_update.cpp` what the helper does, `app_setup_linux.cpp` the app's side.
The app and the helper speak lines of text:

```text
helper  {"phase": "ready"}              after the password
app     index <size>\n<bytes>
app     file <sha256> <size>\n<bytes>   for each package
app     end\n
helper  {"phase": "install"}            no way back from here
helper  {"ok": true, "agent": true}     or {"ok": false, "code": "...", "error": "..."}
```

## Folders

| | Windows | Linux |
|---|---|---|
| Cache, at most 1 GiB | `%LOCALAPPDATA%\DriveLink\update\cache` | `$XDG_CACHE_HOME/drivelink/update`, or below `~/.cache` |
| State | `%LOCALAPPDATA%\DriveLink\update\state` | `$XDG_STATE_HOME/drivelink/update`, or below `~/.local/state` |
| Backups, never deleted | `%LOCALAPPDATA%\DriveLink\backups` | `$XDG_DATA_HOME/drivelink/backups`, or below `~/.local/share` |

Above its limit the cache loses the files used longest ago, but none of the last hour.

## Compatibility

`assess()` takes everything that is to be installed together, because a main and its auxes are one set. Its findings are
sorted: refusals, then steps in the order to take them, then notes.

- **Another core version** (distribution/D-49): a newer one needs the app first, if the index has an app of that version for this system.
  Otherwise it is refused, as an older one is, and the finding names the newest firmware that fits.
- **A single `.bin`** has no core version in its descriptor. `openImage()` finds it out from the index or from this app's own version, and
  otherwise the verdict has the note `core_unknown` (distribution/D-48).
- **What the link doesn't tell** (an H723's loader, PSRAM, flash size, the format of the saved layout) is a note, unless the caller knows it.
- **A main of an older core version** can be updated over its link if libdrivelink knows the version (`updatesCore()`, distribution/D-1).
  Update mode has nothing for auxes, so they wait until their main is updated. Through the agent an older main gets only the methods over a
  cable until DU8, as every main of an unknown version does.

## The cable of an ESP32-S3

The method `serial_rom` (`serial_rom.cpp`) speaks with the chip's ROM loader over a serial port, through esp-serial-flasher (`rom_loader.cpp`) and our own
port (`board_port.cpp`). It is for a main and an aux.

- **The reset.** `board_port.cpp` is the only code that moves DTR and RTS, and only for `look()` and a run. Opening a link never does. On the S3's
  own USB port and on a board without the reset circuit the user presses the buttons: `MethodProgress::ask` says which, and the method
  waits for 60 s.
- **Refused before anything is written:** another chip, secure boot, flash encryption, secure download mode, too little flash, the wrong PSRAM.
- **What is written:** the parts of the package, never `merged`, so the saved configuration stays. A part that is on the board already is
  skipped. The app goes first and `ota_data` last. Each part is checked by its MD5, and a wrong one is written once more.
- **The start of the app** is erased first and written last, so an app that was cut is none: the board isn't taken for one with the new version.
- **Full erase** (`Request::erase_all`) clears the configuration and the name too. It is done only for a request that asks for it, never because
  an earlier one did. The ROM loader reaches 16 MB: what a larger flash has beyond stays, and the result says so.
- **The image** is the one that is on the board, or `esp32s3` for a blank one. An aux needs its own, by `Request::image`.
- **Afterwards** a main has to answer with the build ID of the file, or the result is `unverified`. An aux, and a main on its own USB port, are checked by the MD5s only.
- **After a cut** the ROM loader is still there. The plan is kept in `state/boards/<MAC>.json` from the first change until every part is checked, or
  until the device is updated over its link. The next `planBoard()` for that board takes up its image and version. A file has to be named again.
- **Starting again.** The firmware starts after a look, a run and a failure if the reset circuit works. Else `FoundBoard::in_loader` says that the
  user has to press RESET.
- **eFuses can't be burned:** the library's sources for that aren't in `vendor/`, and `host-no-efuse-writer` looks for them in our programs.
- **Another way in for tests:** a `tcp://` port works only with `MethodSettings::tcp`, which no shipped program sets.

## DFU

The method `dfu` writes an H723 or an F411 through the USB loader in its ROM. Its endpoint is `dfu://SERIAL`, or `dfu://` for the only board
there. An H723 with a normal endpoint is sent into its loader first, and its plan uses `dfu` when `Request::cable` asks for it or OTA can't do it.
An F411 has no way into its loader but its buttons, so the plan of a main sends the user to the aux's own cable.

- **A look** changes nothing, so it needs no consent: it reads the chip and the app's descriptor. A board whose app was cut counts as blank. It waits 60 s for
  a board that the user still has to put into its loader, and 5 s for one that has just appeared and can't be opened yet.
- **The image** is the one that the board has. A blank STM32 doesn't say which board it is, so it always needs `Request::image` (distribution/D-DU7b-1).
  That name also lifts the refusal of another board with the same chip, such as an F411 on the other bus. A file has to have the named image
  (distribution/D-DU7b-7).
- **The Windows driver.** Windows has no driver of its own for ST's loader. `dfu_driver_windows.cpp` assigns Windows' "WinUsb Device" to the one board with the
  serial, with no package or certificate of ours. That needs an administrator: a program without those rights starts the `drivelink-cli` beside
  it, which does only this step (distribution/D-DU7b-6). `look()` does it only with `give_driver`, a run always, and the plan says so first.
- **Only the internal flash.** `DfuClient::send()` is the one place that sends data, and it refuses whatever isn't a sector or an address of that flash.
  Only the ID byte in the ROM can be read besides. There is no code for option bytes, a mass erase or "read unprotect". Don't add any.
- **The chip** has to fit the package, by the loader's text and the ID byte of its ROM. Otherwise nothing is erased. An H723 with the loader V9.1 is refused,
  since its text is wrong and an H743 has the same ID.
- **The order** is the loader or bootloader, if it differs, then the app, then what the app can't start without: the H723 app's first sector or the F411's
  record. That part is erased before everything else, so a board that was cut never looks complete. So is old data behind an H723's app, which its
  loader would record with the app, before that app is written. Each sector is read back, since the ROM loader reports no error for a protected one.
- **The end** is the board running that build: an H723 says so over its link, an F411 on its USB console, which names the GNU build ID of its image and not
  the descriptor's. An unfinished update in the H723's journal
  costs a second write. A board that doesn't show the build gives `unverified`, and one that runs it on trial and can't be confirmed `held_back`.
- **A cancel** works between two sectors of the app and while it waits for the board, never in the loader or bootloader.
- **After a cut** the plan is kept as for an ESP32-S3, by the board's serial.

`dfu_client.cpp` has the protocol (ST's AN3156), `dfu_usb.cpp` libusb, `dfu_method.cpp` the steps, `dfu_boards.cpp` the boards once they run,
`dfu_driver_windows.cpp` the driver.

## Dependencies

| | Where from | For |
|---|---|---|
| Monocypher 4.0.3 | [vendor](../../vendor/README.md) | Ed25519 signatures |
| miniz 3.1.2 | [vendor](../../vendor/README.md), only its reading part. `miniz/miniz_export.h` replaces the header that its own build makes | Zip files |
| esp-serial-flasher 2.2.0 | [vendor](../../vendor/README.md), only the parts for a serial port, without the stubs and the eFuse code. `esp_serial_flasher/serial_only.c` stands for its other buses | The ROM loader of an ESP32-S3 |
| Asio | As libdrivelink | The serial port |
| nlohmann JSON | As the CLI | JSON |
| WinHTTP | Windows | HTTPS |
| libcurl | Ubuntu's package: `libcurl4-openssl-dev` to build | HTTPS |
| libusb 1.0 | Windows: a DLL from its pinned source archive, 1.0.30 (`host/cmake/Libusb.cmake`). Ubuntu's package: `libusb-1.0-0-dev` to build | DFU |

The notices of Monocypher, miniz, esp-serial-flasher and libusb are in `host/notices` and `host/gui/notices`. The Debian package depends on libcurl,
libusb and `ca-certificates`. On Windows a program that links the library needs `libusb-1.0.dll` beside it: `drivelink_beside_libusb(program)` in CMake.

## Tests

On Ubuntu `ubuntu_update_smoke.py` updates real packages in a clean container. Besides that there are `host-update-unit`, `host-update`, `host-firmware-cli`, `host-firmware-cable` and `host-firmware-dfu`; see [host/test](../test/README.md). The second one runs `update_probe` against a
server on this PC, the third one installs on vdev, and the last two on fake ROM loaders. The [QEMU job](../../docs/qemu.md) flashes the real image through the real
ROM. `Source` gives a test its own keys, index address and plain HTTP, and no shipped program sets it.
`fake_dfu.hpp` is an STM32 with its ROM loader, and an H723 there runs the real engine of its own loader. `update_probe dfu-install` writes a real board.
Over HTTPS it tests only that a certificate nobody trusts is refused: a download that succeeds needs a trusted one, so that was
tried by hand.
