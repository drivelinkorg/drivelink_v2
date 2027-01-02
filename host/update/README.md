# Update library

`drivelink_update` finds the versions of DriveLink, downloads them, checks them and says whether they fit a device. It is a
C++23 library without Qt on top of [libdrivelink](../libdrivelink/README.md), which doesn't know it: the ROS plugin gets none of its HTTP
or signature code (distribution/D-27). The GUI and the CLI update themselves with it.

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
| `error.hpp` | `UpdateError`, whose code has a fixed name |

```cpp
const auto folders = userFolders();
const ChannelStore channels(folders.state);
const auto index = channels.refresh(Channel::Main);
const auto &version = index.versions[0];
const auto candidate = candidateOf(version, "esp32s3"); // with its withdrawal; none for a package that we can't read

Installed installed{{DRIVELINK_VERSION, ownSpeaks(), {"windows", "", "amd64"}}, {}, installedMain(client.info()), {}};
const auto answer = assess(installed, {candidate, {}}, {&index});
if (candidate && answer.verdict != Verdict::Refused) {
    const Cache cache(folders.cache);
    const auto &download = version.package("esp32s3")->downloads[0];
    cache.fetch(download);
    const auto firmware = openPackage(cache.read(download), &candidate->record);
}
```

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

## Dependencies

| | Where from | For |
|---|---|---|
| Monocypher 4.0.3 | [vendor](../../vendor/README.md) | Ed25519 signatures |
| miniz 3.1.2 | [vendor](../../vendor/README.md), only its reading part. `miniz/miniz_export.h` replaces the header that its own build makes | Zip files |
| nlohmann JSON | As the CLI | JSON |
| WinHTTP | Windows | HTTPS |
| libcurl | Ubuntu's package: `libcurl4-openssl-dev` to build | HTTPS |

Whoever links the library into a shipped program adds the notices of Monocypher and miniz to `host/notices` and
`host/gui/notices`.

## Tests

`host-update-unit` and `host-update`; see [host/test](../test/README.md). The second one runs `update_probe` against a server on this PC.
Over HTTPS it tests only that a certificate nobody trusts is refused: a download that succeeds needs a trusted one, so that was
tried by hand.
