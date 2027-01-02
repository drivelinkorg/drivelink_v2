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
| `plan.hpp` | `makePlan()`: the ordered steps from what is installed to what is wanted. Pure |
| `method.hpp` | `UpdateMethod`: one way to get firmware onto a controller. `methods()` lists those of this build |
| `dfu.hpp` | STM32 boards in the USB loader of their ROM: `usbDfuBus()` lists and opens them, `dfuSerial()` names a board by its unique ID |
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

On Windows the [setup](../gui/installer/README.md) does the work; its README has the handover. Elsewhere `appSystem()` is empty
and nothing installs: on Ubuntu apt updates DriveLink until DU10b.

- **`newestApp(index, installed)`** is the version to offer. It passes over withdrawn versions and packages that don't fit. An older version
  comes up only from another channel than the installed version's, because the user chose that channel.
- **`ownAppCopy()`** describes the installation that this program belongs to. It is empty for a build folder, which can't update itself.
- **`AppInstaller`** starts the setup of an offer (`install()`) or the kept one of the version before (`goBack()`). When it returns, the setup
  runs and the caller has a minute to end. When it throws, nothing has changed and the caller goes on. `takeResult()` tells the next start once
  whether the update was done.
- **`AppWindowMark`** is held by each window of the app. No setup replaces files while one exists.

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

## DFU

The method `dfu` writes an H723 or an F411 through the USB loader in its ROM. Its endpoint is `dfu://SERIAL`; an H723 with a normal
endpoint is sent into its loader first. Plans don't use it before phase DU7b and go on sending the user to the cable.

- **Only the internal flash.** `DfuClient::send()` is the one place that sends data, and it refuses whatever isn't a sector or an address of that flash.
  Only the ID byte in the ROM can be read besides. There is no code for option bytes, a mass erase or "read unprotect". Don't add any.
- **The chip** has to fit the package, by the loader's text and the ID byte of its ROM. Otherwise nothing is erased. An H723 with the loader V9.1 is refused,
  since its text is wrong and an H743 has the same ID.
- **The order** is the loader or bootloader, if it differs, then the app, then what the app can't start without: the H723 app's first sector or the F411's
  record. That part is erased before the app, and so is old data behind an H723's app, which its loader would record with the app. Each sector is read back, since the ROM loader reports no error for a protected one.
- **The end** is the board running that build: an H723 says so over its link, an F411 on its USB console, which names the GNU build ID of its image and not
  the descriptor's. An unfinished update in the H723's journal
  costs a second write. A board that doesn't show the build gives `unverified`.
- **A cancel** works between two sectors of the app and while it waits for the board, never in the loader or bootloader.

`dfu_client.cpp` has the protocol (ST's AN3156), `dfu_usb.cpp` libusb, `dfu_method.cpp` the steps, `dfu_boards.cpp` the boards once they run.

## Dependencies

| | Where from | For |
|---|---|---|
| Monocypher 4.0.3 | [vendor](../../vendor/README.md) | Ed25519 signatures |
| miniz 3.1.2 | [vendor](../../vendor/README.md), only its reading part. `miniz/miniz_export.h` replaces the header that its own build makes | Zip files |
| nlohmann JSON | As the CLI | JSON |
| WinHTTP | Windows | HTTPS |
| libcurl | Ubuntu's package: `libcurl4-openssl-dev` to build | HTTPS |
| libusb 1.0 | Windows: a DLL from its pinned source archive, 1.0.30 (`host/cmake/Libusb.cmake`). Ubuntu's package: `libusb-1.0-0-dev` to build | DFU |

The notices of Monocypher, miniz and libusb are in `host/notices` and `host/gui/notices`. The Debian package depends on libcurl, libusb and
`ca-certificates`. On Windows a program that links the library needs `libusb-1.0.dll` beside it: `drivelink_beside_libusb(program)` in CMake.

## Tests

`host-update-unit`, `host-update` and `host-firmware-cli`; see [host/test](../test/README.md). The second one runs `update_probe` against a server on this PC,
the third one installs on vdev. `Source` gives a test its own keys, index address and plain HTTP, and no shipped program sets it.
`fake_dfu.hpp` is an STM32 with its ROM loader, and an H723 there runs the real engine of its own loader. `update_probe dfu-install` writes a real board.
Over HTTPS it tests only that a certificate nobody trusts is refused: a download that succeeds needs a trusted one, so that was
tried by hand.
