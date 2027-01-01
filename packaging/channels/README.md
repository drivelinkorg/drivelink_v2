# Package records and the channel index

What a DriveLink package says about itself, and the signed list of versions that the app, the CLI and the agent
read. The design is in [plans/distribution](../../plans/distribution/design.md).

| File | What |
|---|---|
| [package.schema.json](package.schema.json) | The package record, `package.json` |
| [index.schema.json](index.schema.json) | The list of versions in a channel index |
| [keys.json](keys.json) | The public keys of both channels. Empty until the user has created them |
| [vectors/](vectors/vectors.json) | Index files with what a reader must say to each |
| [package_record.py](../../tools/package_record.py), [channel_index.py](../../tools/channel_index.py) | Make and check records; check an index |

The schemas use a part of JSON Schema 2020-12, which [json_schema.py](../../tools/json_schema.py) checks. A pattern
matches the whole text.

## Package record

- **Where.** A firmware package holds it as `package.json`. An app's record lies beside its packages as
  `drivelink-app-<version>-<system>-<arch>.json`: one for the Windows installer, one for the Debian packages of each
  Ubuntu release and architecture. The ROS packages have none (distribution/D-38).
- **The numbers** in `speaks`, `needs` and `stores` are read from the constants in the code. A native test
  compares them with what the compiler sees.

| Field | Meaning |
|---|---|
| `schema` | `major.minor`, see [versions of the format](#versions-of-the-format) |
| `kind` | `firmware` or `app` |
| `name` | The same in every version: the image (`esp32s3`, `stm32h723`, `f411_spi`), or the app's system (`windows-amd64`) |
| `version`, `channel`, `commit`, `built` | `channel` follows from the version: `release`, `main`, or `dev` for any other build |
| `public` | Whether the package may be in a public channel, and the reason if not: a USB ID reserved for testing, or an image not yet checked on a board |
| `target` | Firmware: main or aux, MCU and boards with their `hwcaps` IDs, image name, a description for users, and for an aux its bus. App: system, release and architecture |
| `files` | Name, role, size and SHA-256. A firmware file has its flash address. `merged` holds the other files in one and covers the saved settings |
| `methods` | How the firmware can be installed: `serial_rom`, `dfu`, `ota`, `aux_update`, `aux_recover` |
| `speaks` | Versions of the core, agent, aux link and diagnostics protocols and of the app descriptor, as far as the program has them |
| `needs` | `loader_boot_abi`: the lowest that the H723's loader must have. `psram`: the kind without which the image doesn't start |
| `stores` | The formats of the saved layout and parameters that a main writes and reads |

## Channel index

`channels/release.json` and `channels/main.json` on the website. Each is one file, so that the list and its
signature can't come from different moments (distribution/D-35):

```json
{"format": 1, "payload": "<the list, as JSON text>", "signature": {"key": "<ID>", "value": "<base64>"}}
```

- **Signature:** Ed25519 (RFC 8032) over the UTF-8 bytes of the text in `payload`, as it is after the JSON
  string is decoded. Nothing is reformatted for it.
- **Key ID:** the first 16 hex digits of the SHA-256 of the 32-byte public key.
- **Keys** are in `keys.json` as 64 hex digits, `current` and `spare` for each channel. A channel without a key
  isn't offered. A key signs indexes of its channel and nothing else.
- **The list** holds the channel, a `sequence` that only grows, and the versions, newest first. Each version
  has its changelog, its packages and, if it was withdrawn, the reason. A withdrawn version stays in the list and isn't
  offered.
- **Downloads.** A package has its record and its files to download, with address, size and SHA-256. Of a firmware
  package that is its zip, of an app package the files of its record. An address may end in another
  name than the file has, because GitHub changes some characters.

### What a reader does

In this order, and it stops at the first refusal. Nothing in the list is looked at before its signature is right.

| | Check | Refusal |
|---|---|---|
| 1 | At most 8 MiB, JSON, exactly the fields above | `envelope` |
| | `format` is 1 | `newer` |
| 2 | The channel has a key | `no_key` |
| | The key ID is one of the channel's two | `unknown_key` |
| 3 | The signature | `signature` |
| 4 | The list's major schema version is 1 | `newer` |
| | The list fits its schema | `schema` |
| 5 | It is of the channel that was asked for | `channel` |
| 6 | `sequence` isn't lower than that of the index the reader has | `sequence` |
| 7 | Versions of this channel only, newest first; each record is right, public, of its version, and fits its downloads | `content` |

- **`newer`** means "update DriveLink first".
- **The spare key** is as good as the current one. A reader that has seen an index signed with it refuses the
  current key of that channel from then on.
- **A package that needs a newer DriveLink** doesn't spoil the list: if its record has another major version, or a later minor one
  with something the reader can't use, such as a new method, the reader shows that package as unusable and the others as
  usual.

### Versions of the format

- **Minor:** a field is added that an older reader can ignore, or a value that only some packages have. A reader
  ignores unknown fields of a later minor version, and only of a later one.
- **Major:** anything else. An older reader refuses it.

### Test vectors

[`vectors/vectors.json`](vectors/vectors.json) names for each file the channel and last sequence a reader is given and
what it must say: `ok` with the key and the unusable packages, or the refusal. Every reader runs all of
them. Their keys are the published test keys of RFC 8032, which protect nothing. After a change of the format write
them again:

    python tools/channel_index.py vectors --write

## Tests

`python tools/unit_tests.py test_package_record`, `test_channel_index`, and the native test "the package record has the
version numbers of the code".
